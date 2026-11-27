#pragma once

// CombatArena — the shared drone/bolt substrate both game systems run on.
//
// This is the "generalize into smaller universal components" core: the arena
// owns a drone roster (marksman + buzzsaw variants with a small FSM), a bolt
// pool, and a deterministic LCG. Its update() runs drone motion, firing, the
// buzzsaw lunge, and all saber collisions, then returns a per-frame Events
// delta the owning system turns into score / combo / health. Spawning and
// win/lose policy stay OUT of the arena — Basic owns bounded sector recipes;
// MeTaImmOrTaLSystem's LevelDirector seeds per-level rosters.
//
// Mechanics mined from the Dojo-Combat-Level-Concepts guide:
//   §1.4 hover / orbit,  §2.4 reflect-to-destroy,  §2.5 attack-token pacing,
//   §3.1/§3.3 buzzsaw lunge + hold-blade contact kill.
//
// gameplay-layer only (glm + Saber). No renderer, no persistence. All
// randomness is a member LCG, so the same tracking replay reproduces the same
// session.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "gameplay/Saber.h"
#include "gameplay/SaberImpactMotion.h"
#include "gameplay/combat/SaberBoltContact.h"
#include "gameplay/combat/SaberImpactResponse.h"
#include "gameplay/combat/ProjectileTravel.h"
#include "gameplay/combat/MeleeSphereContact.h"
#include "gameplay/combat/MeleeSolidObservation.h"
#include "gameplay/combat/MeleeExactAuthority.h"
#include "gameplay/combat/MeleeEventChronology.h"
#include "gameplay/combat/MeleePhaseStep.h"
#include "gameplay/combat/MeleeSolidTrajectory.h"
#include "gameplay/combat/MeleeSolidProjectileContact.h"
#include "gameplay/combat/MeleeCutTraversal.h"
#include "gameplay/combat/MeleeCutAssessment.h"
#include "gameplay/combat/MeleeShellPlaneSplit.h"
#include "gameplay/combat/MeleeFragmentMassProperties.h"
#include "gameplay/combat/MeleeModeledCutAdmission.h"
#include "gameplay/combat/AttackScheduleState.h"
#include "gameplay/combat/AttackExposure.h"
#include "gameplay/combat/AttackBearing.h"
#include "gameplay/PresentationCue.h"

namespace mdojo {

enum class DroneVariant {
    Marksman,  // hovers, fires deflectable bolts (ranged defense)
    Buzzsaw,   // legacy sphere or cold opt-in exact-solid, neither grades cuts
};

enum class DroneState {
    Idle,        // hovering near anchor
    Telegraph,   // charging / revving before an attack (the readable "tell")
    Lunging,     // buzzsaw ballistic commit toward the player
    Recovering,  // drifting back to anchor after a whiff
};

struct Drone {
    glm::vec3 anchor{0.0f};    // hover-path centre
    glm::vec3 position{0.0f};
    glm::vec3 previousPosition{0.0f};
    bool      travelHistoryValid = false;  // never sweep through respawn
    float     phase      = 0.0f;
    float     hoverScale = 1.0f; // recipe bounds marksman drift; campaign stays full-size
    float     shootIn    = 1.5f;  // seconds to next bolt (marksman)
    float     respawnIn  = 0.0f;  // seconds until respawn when !alive
    bool      alive      = true;
    DroneVariant variant = DroneVariant::Marksman;
    DroneState   state   = DroneState::Idle;
    float     stateTimer = 0.0f;  // FSM dwell timer (telegraph / recover / lunge)
    glm::vec3 lungeVel{0.0f};     // committed buzzsaw velocity while Lunging
    MeleeSphereContact meleeContact{}; // current legacy intercept, not a cut verdict
    // Rules-time rotor and exact-solid observations. Legacy sphere remains the
    // normal product policy; experimental exact authority is cold opt-in.
    MeleeSolidPose solidPose{};
    bool solidPoseHistoryValid = false;
    MeleeSolidObservation solidObservation{};
    // Accepted rules-time body motion, borrowed by returned-bolt armor. If a
    // contact stops the lunge early, the remainder of the step is stationary.
    MeleeSolidMotion solidStepMotion{};
    bool solidStepMotionValid = false;
    // Experimental policy: complete accepted-step phase trajectory consumed
    // by returned bolts. It is independent of the legacy spherical history.
    MeleeSolidTrajectory solidTrajectory{};
    MeleePhaseStep meleePhaseStep{};
    // Research-only, completed-step receipt. The pending terminal outcome is
    // committed once, after returned-bolt contact uses the staged motion.
    MeleeStepChronology meleeTimeline{};
    MeleePendingStep meleePending{};
    // C1a: non-scoring, finite post-core-contact shell traversal observations.
    MeleeCutTrace meleeCutTrace{};
    AttackCutFollowupTicket cutFollowup{}; // originating finished core attack only
    // C2c2 color-only research arcade outcome, explicitly distinct from an
    // observational cutting verdict. A completed receipt survives death for
    // the brief visual confirmation, but is retired when the actor respawns.
    MeleeModeledCutAdmission committedModeledCut{};
    std::uint64_t modeledCutReviewedAttackId = 0; // at most one terminal evaluation
    float modeledCutColorSeconds = 0.0f; // presentation-only, no hitbox or debris
    float stoppedUngradedColorSeconds = 0.0f; // purple; explicitly NOT a cut
    bool ungradedStopCuePending = false; // one accepted-step event, after cut arbitration
    std::size_t reservedBolt = AttackScheduleState::kNone; // charge owns an inactive slot
    std::uint64_t actorLifetime = 0;
    std::uint8_t authoredLane = kAttackUnassignedLane;
    AttackTicket attack{};
};

struct Bolt {
    glm::vec3 position{0.0f};
    glm::vec3 velocity{0.0f};
    float     life      = 0.0f;
    int       shooter   = -1;    // origin metadata only; never an aim destination
    bool      active    = false;
    bool      reserved  = false; // unavailable to other charging marksmen
    bool      deflected = false;
    bool      spawnPending = false; // fire occurs at the end of its creation step
    bool      bladeContactLatched = false;
    float     kineticEnergyJ = 0.0f;
    bool      kineticEnergyValid = false;
    float     lastImpulseNs = 0.0f;
    AttackTicket attack{}; // retained origin identity after return; one lifecycle owner
};

class CombatArena {
public:
    static constexpr std::size_t kMaxBolts = 12;
    static_assert(MeleeStepChronology::kMaxReturnedBolts == kMaxBolts);

    static constexpr float kDroneRadius         = 0.18f;
    static constexpr float kDroneRespawnSeconds = 2.5f;
    static constexpr float kBoltSpeed           = 5.0f;
    static constexpr float kBoltRadius          = 0.03f;
    static constexpr float kBoltLifeSeconds     = 6.0f;
    static constexpr float kPlayerHitRadius     = 0.28f;
    static constexpr float kOffHandBlockRadius  = 0.38f;  // generous guard "catch" radius covering elevated marksman hover + spread envelope
    static constexpr float kPlayerCapsuleDrop   = 1.3f;  // head down to hips
    static constexpr float kShootMinSeconds     = 1.3f;
    static constexpr float kShootMaxSeconds     = 2.6f;
    static constexpr float kChestDrop           = 0.35f; // head down to chest aim
    static constexpr float kMarksmanTelegraph   = 0.45f; // charge (whine + glow) before firing

    // Buzzsaw (intercept) tuning — doc §3.1.
    static constexpr float kLungeSpeed          = 3.2f;
    static constexpr float kLungeTelegraph      = 0.5f;   // rev time before commit
    static constexpr float kLungeIdleMin        = 0.4f;   // hover before telegraph
    static constexpr float kLungeRecover        = 1.1f;   // drift back after whiff
    static constexpr float kLungeTimeout        = 1.5f;   // give up an overshoot
    static constexpr float kModeledCutColorSeconds = 0.24f;
    static constexpr float kUngradedStopColorSeconds = 0.18f;
    // Explicit ARCADE shell-only accounting mass, not measured drone mass.
    static constexpr double kModeledCutVirtualShellMassKg = 1.0;
    static constexpr float kBuzzsawBodyRadius = MeleeSpherePolicy::kBodyRadiusM;
    static constexpr float kBuzzsawReachRadius = MeleeSpherePolicy::kHeadReachRadiusM;

    // Regular pressure pacing: one telegraph/hostile projectile/lunge at a
    // time, followed by cooldown. The arena stays policy-
    // neutral: Basic enables this for readable standalone play, while other
    // modes choose their own pacing through Config.
    struct Config {
        bool  autoRespawn    = true;   // dead drones respawn in place at anchor
        bool  useAttackToken = false;  // gate attacks through a single token
        float tokenCooldown  = 0.6f;   // seconds between successive attackers
        // Explicit opt-in research observation. Does not change collision,
        // scoring, actor lifetimes, renderer submission or persistence schema.
        // Exact-solid narrow queries are intentionally not charged to Basic.
        bool observeMeleeSolids = false;
        // Cold research-only authority, not a persisted mode or Basic selector.
        // Switching policy retires the current attack and invalidates history.
        MeleeCollisionAuthority meleeAuthority = MeleeCollisionAuthority::LegacySphere;
        // Research-only color-commit rule, disabled by default on BOTH platform
        // roots. The older pure ResearchArcadeCandidate option is NOT sufficient
        // to mutate gameplay. Public selection needs versioned policy evidence.
        MeleeModeledCutRule modeledCutRule = MeleeModeledCutRule::Disabled;
    };

    // Everything the arena needs from the player each frame.
    struct Input {
        glm::vec3    head{0.0f};
        // `head` is recorder data, not proof of a live player pose. The
        // gameplay adapter supplies this from TrackingFrame; it gates only
        // head-dependent rules (aiming and player collisions). It defaults to
        // true so direct arena hosts that deliberately provide a head position
        // retain the established standalone-input contract.
        bool         headTracked   = true;
        SaberSegment saber;
        SaberSegment previousSaber;
        bool         saberValid    = false;
        // Desktop-only, explicitly requested arcade guard; never physical
        // blade-contact evidence. The canonical desktop grip opts into it.
        bool         desktopAutoDeflect = false;
        // True only when previousSaber and saber belong to one continuous
        // canonical source segment. GameSystem::breakKinematicContinuity()
        // invalidates SaberController history before the next accepted sample,
        // preventing a tracking/recenter jump from becoming a giant deflect.
        bool         saberSweepValid = false;
        // Completed evidence for physical contact/response; raw poses remain
        // recorder-owned and presentation cannot select an impact velocity.
        SaberImpactMotion saberImpactMotion;
        bool saberImpactMotionProvided = false;
        SaberContactMode saberContactMode = SaberContactMode::MinimalForgiveness;
        float        deflectRadius = saberContactRadius(SaberContactMode::MinimalForgiveness) + kBoltRadius;
        // Basic supplies the frozen encounter yaw basis. Other hosts explicitly
        // leave bearings unknown until they provide an admitted authoring frame.
        glm::vec3 exposureRight{1.0f, 0.0f, 0.0f}, exposureForward{0.0f, 0.0f, -1.0f};
        bool exposureFrameValid = false;
        double       appTime       = 0.0;
        float        dt            = 0.0f;
        // Off-hand guard: true while the left hand is raised into the same
        // "engaged" band movement/MovementCoverage.h already watches for its
        // OffHandPassive coaching nudge (kOffHandRaiseBandM). Wiring that same
        // read into combat turns a previously purely-advisory signal into a
        // real, in-fiction two-handed brace against ranged fire: hold the off
        // hand up and it can stop a marksman bolt outright, no blade required.
        bool         offHandGuardActive   = false;
        glm::vec3    offHandGuardPosition{0.0f};  // left controller world position
    };

    // Per-frame outcome the owning system scores against.
    struct Events {
        int deflections  = 0;  // bolts turned by the blade this frame
        int deflectKills = 0;  // drones killed by a returned bolt
        int contactKills = 0;  // ungraded sphere-proxy interceptions; not accurate slices
        int modeledCutKills = 0; // explicit arcade model, never observed physical severance
        int playerHits   = 0;  // bolt or lunge that reached the player (total)
        int playerHitsLunge = 0;  // subset of playerHits caused by a buzzsaw
                                   // lunge (vs. a marksman bolt) — the two hit
                                   // kinds carry different damage, and a level
                                   // (e.g. Survival) can mix both variants in
                                   // the same frame, so the source must be
                                   // distinguishable, not just counted.
        int offHandBlocks = 0;  // bolts stopped by a raised off-hand guard —
                                 // no damage, no score, distinct from a
                                 // saber deflection (the bolt is simply
                                 // absorbed, not turned back on its shooter).
    };

    void setConfig(const Config& requested) {
        Config c = requested;
        if (c.meleeAuthority != MeleeCollisionAuthority::LegacySphere &&
            c.meleeAuthority != MeleeCollisionAuthority::ExactSolidsResearch)
            c.meleeAuthority = MeleeCollisionAuthority::LegacySphere;
        // Only the deliberately stronger color-commit option may be installed
        // as a mutable arena policy; the C2c1 read-only Candidate vocabulary
        // cannot silently turn into a drone kill when supplied via Config.
        if (c.modeledCutRule != MeleeModeledCutRule::ResearchArcadeColorCommit)
            c.modeledCutRule = MeleeModeledCutRule::Disabled;
        if (c.meleeAuthority != MeleeCollisionAuthority::ExactSolidsResearch)
            c.modeledCutRule = MeleeModeledCutRule::Disabled;
        if (c.useAttackToken != m_config.useAttackToken ||
            c.meleeAuthority != m_config.meleeAuthority ||
            c.modeledCutRule != m_config.modeledCutRule) quiesceThreats(0.0f);
        if (c.observeMeleeSolids != m_config.observeMeleeSolids ||
            c.meleeAuthority != m_config.meleeAuthority ||
            c.modeledCutRule != m_config.modeledCutRule) {
            for (Drone& d : m_drones) {
                d.solidPoseHistoryValid = false;
                d.solidObservation = {};
                d.solidStepMotionValid = false;
                d.solidTrajectory = {};
                d.meleePhaseStep = {};
                d.meleeTimeline = {};
                d.meleePending = {};
                closeCutFollowup(d, AttackCutFollowupOutcome::Interrupted);
                d.meleeCutTrace = {};
                d.cutFollowup = {};
                d.modeledCutReviewedAttackId = 0;
                d.committedModeledCut = {};
                d.modeledCutColorSeconds = 0.0f;
                d.stoppedUngradedColorSeconds = 0.0f;
            }
        }
        m_config = c;
        if (!std::isfinite(m_config.tokenCooldown) || m_config.tokenCooldown < 0.0f) {
            m_config.tokenCooldown = 0.6f;
        }
    }
    const Config& config() const { return m_config; }
    float attackTokenDelaySeconds() const noexcept { return m_schedule.delay(); }
    const AttackScheduleState& attackSchedule() const noexcept { return m_schedule; }
    const AttackExposureSummary& attackExposure() const noexcept { return m_exposure.summary(); }
    bool canBindExposureBlock(std::uint32_t index) const noexcept { return m_exposure.canBindBlock(index); }
    bool bindExposureBlock(std::uint32_t index) noexcept { return m_exposure.bindBlock(index); }

    // Cold-path roster capacity. Modes with a fixed maximum encounter size can
    // reserve once during construction, then rebuild spatial state after an XR
    // reference-space discontinuity without introducing heap work into the
    // accepted-frame path. Capacity is retained by reset().
    void reserveDrones(std::size_t count) {
        m_drones.reserve(count);
        // Cold-path cue storage: one small fixed set per drone/bolt. Basic's
        // larger sector roster must not grow this vector on its accepted step.
        // A single exact stop may add one feedback cue alongside a phase
        // warning; reserve cold capacity for every admitted roster actor.
        m_cues.reserve(count * 3 + kMaxBolts * 3);
    }

    Drone& addDrone(DroneVariant variant, const glm::vec3& anchor, float phase,
                    float hoverScale = 1.0f, std::uint8_t authoredLane = kAttackUnassignedLane) {
        Drone d;
        d.actorLifetime = m_exposure.newActorLifetime();
        d.alive = d.actorLifetime != 0;
        d.authoredLane = authoredLane <= kAttackUnassignedLane ? authoredLane : kAttackUnassignedLane;
        d.variant  = variant;
        d.anchor   = anchor;
        d.position = anchor;
        d.solidPose.position = glm::dvec3(anchor);
        d.phase    = phase;
        d.hoverScale = std::isfinite(hoverScale) ? glm::clamp(hoverScale, 0.0f, 1.0f) : 1.0f;
        d.shootIn  = kShootMinSeconds;
        m_drones.push_back(d);
        return m_drones.back();
    }

    // Wipe transient spatial roster + bolts + attack token while retaining
    // config, deterministic RNG and cumulative combat statistics. Level
    // transitions and tracking-reference re-anchors can therefore rebuild a
    // roster without leaving a bolt with a stale shooter index or rewriting
    // already-observed session outcomes.
    void reset() {
        cancelAttackTickets();
        m_exposure.closeContinuity();
        for (Drone& drone : m_drones)
            closeCutFollowup(drone, AttackCutFollowupOutcome::Interrupted);
        m_drones.clear();
        for (Bolt& b : m_bolts) b = {};
        m_cues.clear();
        m_schedule.reset();
        m_headHistoryValid = m_guardHistoryValid = false;
    }

    // Advance the frame-scoped presentation-cue lifetime when a mode deliberately
    // skips arena simulation for this rule step (for example Basic recovery or
    // controller-loss safety). `update()` also clears cues on normal steps; this
    // narrow seam prevents a previous PlayerHit/charge cue from being replayed by
    // audio/haptics merely because combat simulation is temporarily quiescent.
    void expirePresentationCues() noexcept {
        m_cues.clear();
        for (Drone& drone : m_drones) {
            drone.meleeContact = {};
            drone.solidObservation = {};
            drone.ungradedStopCuePending = false;
            // Called externally when an arena rules step was deliberately
            // skipped; a stale rigid predecessor cannot cross that gap.
            drone.solidPoseHistoryValid = false;
            drone.solidStepMotionValid = false;
            drone.solidTrajectory = {};
            drone.meleePhaseStep = {};
            drone.meleeTimeline = {};
            drone.meleePending = {};
            drone.meleeCutTrace.breakContinuity();
            closeCutFollowup(drone, AttackCutFollowupOutcome::ContinuityLost);
        }
    }

    // Cancel only immediate attack pressure while preserving the authored roster,
    // deterministic RNG, lifetime combat counters, and cues already emitted by
    // the completed update. Basic uses this for startup grace, hull recovery,
    // and controller-reacquisition safety so play cannot begin/resume into a
    // stale bolt or half-completed telegraph. `resumeDelay`
    // begins counting only when update() resumes, making a paused recovery safe.
    void quiesceThreats(float resumeDelay) noexcept {
        const float delay = std::isfinite(resumeDelay) ? glm::max(0.0f, resumeDelay) : 0.0f;
        cancelAttackTickets();
        m_exposure.closeContinuity();
        for (Bolt& bolt : m_bolts) bolt = {};
        m_headHistoryValid = m_guardHistoryValid = false;
        // `resumeDelay` is a minimum grace, never a request to shorten an
        // already-longer startup/recovery cadence. This matters when transient
        // controller loss happens during the initial safe window.
        m_schedule.quiesce(delay);

        for (Drone& drone : m_drones) {
            drone.reservedBolt = AttackScheduleState::kNone;
            drone.meleeTimeline = {};
            drone.meleePending = {};
            drone.meleeCutTrace.breakContinuity();
            closeCutFollowup(drone, AttackCutFollowupOutcome::Interrupted);
            drone.modeledCutColorSeconds = 0.0f;
            drone.stoppedUngradedColorSeconds = 0.0f;
            if (!drone.alive) continue;
            drone.state = DroneState::Idle;
            drone.stateTimer = 0.0f;
            drone.lungeVel = glm::vec3(0.0f);
            drone.solidPoseHistoryValid = false;
            drone.solidObservation = {};
            drone.solidStepMotionValid = false;
            drone.solidTrajectory = {};
            drone.meleePhaseStep = {};
            if (drone.variant == DroneVariant::Marksman) {
                drone.shootIn = glm::max(drone.shootIn, delay);
            }
        }
    }

    Events update(const Input& in) {
        Events ev;
        // Normal accepted steps must preserve the previous rigid pose, unlike
        // an external skipped-step cue expiry. Completed contacts still expire
        // before the next transaction starts.
        m_cues.clear();
        for (Drone& drone : m_drones) {
            drone.meleeContact = {};
            drone.solidObservation = {};
            drone.ungradedStopCuePending = false;
            drone.meleeTimeline = {};
            drone.meleePending = {};
            drone.solidTrajectory = {};
            drone.meleePhaseStep = {};
        }
        if (!std::isfinite(in.dt) || in.dt <= 0.0f) {
            for (Drone& drone : m_drones) {
                drone.solidPoseHistoryValid = false;
                drone.solidStepMotionValid = false;
                drone.meleeCutTrace.breakContinuity();
                closeCutFollowup(drone, AttackCutFollowupOutcome::ContinuityLost);
            }
            return ev;
        }
        if (!in.headTracked || !finiteSaberVector(in.head) || !std::isfinite(in.appTime) ||
            !std::isfinite(static_cast<float>(in.appTime))) {
            quiesceThreats(m_config.tokenCooldown);
            return ev;
        }
        const glm::vec3 head  = in.head;
        const glm::vec3 chest = head - glm::vec3(0.0f, kChestDrop, 0.0f);
        const float t  = static_cast<float>(in.appTime);
        const float dt = in.dt;

        m_schedule.advance(dt);

        for (std::size_t i = 0; i < m_drones.size(); ++i) {
            Drone& d = m_drones[i];
            d.previousPosition = d.position;
            d.travelHistoryValid = d.alive;
            d.stoppedUngradedColorSeconds = std::max(0.0f,
                d.stoppedUngradedColorSeconds - dt);
            if (!d.alive) {
                // Completed rules time, not render frames, owns finite color
                // confirmation. This actor is already noncolliding/nonattacking.
                d.modeledCutColorSeconds = std::max(0.0f,
                    d.modeledCutColorSeconds - dt);
                if (m_config.autoRespawn) {
                    d.respawnIn -= dt;
                    if (d.respawnIn <= 0.0f) {
                        d.actorLifetime = m_exposure.newActorLifetime();
                        d.alive = d.actorLifetime != 0;
                        d.attack = {};
                        d.shootIn    = kShootMinSeconds;
                        d.state      = DroneState::Idle;
                        d.stateTimer = 0.0f;
                        d.solidPose.position = glm::dvec3(d.position);
                        d.solidPoseHistoryValid = false;
                        d.solidObservation = {};
                        d.solidStepMotionValid = false;
                        d.solidTrajectory = {};
                        d.meleePhaseStep = {};
                        closeCutFollowup(d, AttackCutFollowupOutcome::Interrupted);
                        d.meleeCutTrace = {};
                        d.cutFollowup = {};
                        d.modeledCutReviewedAttackId = 0;
                        d.committedModeledCut = {};
                        d.modeledCutColorSeconds = 0.0f;
                        d.stoppedUngradedColorSeconds = 0.0f;
                    }
                }
                continue;
            }
            if (d.variant == DroneVariant::Marksman) {
                updateMarksman(i, d, t, dt, chest, in);
            } else {
                const DroneState phaseAtBegin = d.state;
                const float timerAtBegin = d.stateTimer;
                if (m_config.meleeAuthority == MeleeCollisionAuthority::ExactSolidsResearch) {
                    d.meleeTimeline.begin(d.actorLifetime, d.attack.id);
                    updateBuzzsawExact(i, d, t, dt, head, in, ev);
                    if (d.meleeCutTrace.active()) advanceMeleeCutTrace(d, in);
                } else {
                    updateBuzzsaw(i, d, t, dt, head, in, ev);
                    advanceMeleeSolidObservation(d, phaseAtBegin, timerAtBegin, in);
                }
            }
        }

        updateBolts(in, head, ev);
        // B2c2: only after the returned-projectile solver has consumed the
        // proposed piecewise exact motion can one melee ticket be finished.
        // Armor is nonlethal; an earlier absorption does not fabricate a stun.
        if (m_config.meleeAuthority == MeleeCollisionAuthority::ExactSolidsResearch) {
            commitExactMeleeDashes(in, ev);
            commitModeledArcadeCuts(ev);
            // Emit the ungraded stop only after same-step cut arbitration.
            // A model-qualified immediate cut cannot be reported as both
            // "intercepted without cut" and "arcade cut" in one cue frame.
            for (Drone& drone : m_drones) {
                if (drone.alive && drone.ungradedStopCuePending)
                    m_cues.push_back({CueId::MeleeStopUngraded, drone.position});
                drone.ungradedStopCuePending = false;
            }
        }
        // Admission is at the completed interval endpoint: every actor has
        // updated readiness before one fair scan, and a new tell does not
        // retroactively consume this interval's time.
        admitAttacks(in);
        m_previousHead = head;
        m_previousGuard = in.offHandGuardPosition;
        m_headHistoryValid = in.headTracked && finiteSaberVector(head);
        m_guardHistoryValid = in.offHandGuardActive && finiteSaberVector(in.offHandGuardPosition);
        return ev;
    }

    const std::vector<Drone>& drones() const { return m_drones; }
    // C2c0: borrowed trace -> plain observational verdict, never a score or
    // cut authority. Unknown actors and default Basic have no such evidence.
    [[nodiscard]] MeleeCutAssessment cutAssessment(std::size_t droneIndex) const noexcept {
        if (m_config.meleeAuthority != MeleeCollisionAuthority::ExactSolidsResearch ||
            droneIndex >= m_drones.size() ||
            m_drones[droneIndex].variant != DroneVariant::Buzzsaw)
            return {};
        return assessMeleeCutTrace(m_drones[droneIndex].meleeCutTrace);
    }
    // Explicit cold/read-side D1a CPU preview. Reconstructs two temporary
    // closed shell meshes only for a qualified interpolation model. This does
    // NOT publish geometry, alter an actor, infer physical severance or score.
    [[nodiscard]] MeleeShellSplitPreview cutShellPreview(std::size_t droneIndex) const noexcept {
        return prepareMeleeShellSplitPreview(cutAssessment(droneIndex));
    }
    // D2a: on-demand, shell-only virtual mass/inertia model. This neither
    // samples tracking nor allocates fragments in the update/render hot path.
    [[nodiscard]] MeleeFragmentMassPair cutShellMassPreview(
        std::size_t droneIndex, double virtualShellMassKg) const noexcept {
        return prepareMeleeFragmentMassPair(cutShellPreview(droneIndex), virtualShellMassKg);
    }
    // C2c1: explicit opt-in modeled GAMEPLAY candidate, not a measured cut
    // and not yet a live kill. A future fragment-publication transaction must
    // decide whether/when such an admitted candidate can become a game event.
    [[nodiscard]] MeleeModeledCutAdmission modeledCutAdmission(
        std::size_t droneIndex, MeleeModeledCutRule rule,
        double virtualShellMassKg) const noexcept {
        if (droneIndex >= m_drones.size()) return {};
        const Drone& d = m_drones[droneIndex];
        MeleeModeledCutOwnerFacts owner;
        owner.actorLifetime = d.actorLifetime;
        owner.attackId = d.attack.id;
        owner.liveBuzzsaw = d.alive && d.variant == DroneVariant::Buzzsaw;
        owner.exactResearchAuthority =
            m_config.meleeAuthority == MeleeCollisionAuthority::ExactSolidsResearch;
        owner.resolvedPhysicalIntercept = d.attack.phase == AttackPhase::Finished &&
            d.attack.end == AttackEnd::Resolved &&
            d.attack.resolution == AttackResolution::InterceptCore;
        owner.attackTransactionQuiescent = d.meleePending.kind == MeleePendingKind::None &&
            d.solidPoseHistoryValid && d.solidTrajectory.complete() &&
            d.meleeTimeline.sealed && !d.meleeTimeline.overflow;
        if (rule != MeleeModeledCutRule::ResearchArcadeCandidate ||
            !owner.liveBuzzsaw || !owner.exactResearchAuthority)
            return assessModeledCutAdmission(rule, owner, {}, {}, {});
        const auto assessment = cutAssessment(droneIndex);
        if (!owner.resolvedPhysicalIntercept || !owner.attackTransactionQuiescent ||
            !assessment.boundedModeledPreviewEligible())
            return assessModeledCutAdmission(rule, owner, assessment, {}, {});
        const auto split = prepareMeleeShellSplitPreview(assessment);
        const auto mass = prepareMeleeFragmentMassPair(split, virtualShellMassKg);
        return assessModeledCutAdmission(rule, owner, assessment, split, mass);
    }
    // The last explicitly committed arcade outcome is transient actor evidence,
    // NOT a physical-cut/technique verdict or a persisted movement-grade fact.
    [[nodiscard]] MeleeModeledCutAdmission committedModeledCut(std::size_t droneIndex) const noexcept {
        return droneIndex < m_drones.size() ? m_drones[droneIndex].committedModeledCut :
            MeleeModeledCutAdmission{};
    }
    const std::array<Bolt, kMaxBolts>& bolts() const { return m_bolts; }
    // Presentation signals emitted during the most recent update() (audio tells,
    // and later haptics/VFX). Valid until the next update() clears them.
    const std::vector<PresentationCue>& cues() const { return m_cues; }
    uint32_t deflections() const { return m_deflections; }
    uint32_t contactQueryAborts() const noexcept { return m_contactQueryAborts; }
    uint32_t impactResponseAborts() const noexcept { return m_impactResponseAborts; }
    uint32_t hitsTaken() const { return m_hitsTaken; }
    uint32_t kills() const { return m_kills; } // includes explicit arcade-model kills
    uint32_t modeledCutKills() const noexcept { return m_modeledCutKills; }
    uint32_t offHandBlocks() const { return m_offHandBlocks; }  // bolts stopped by the off-hand guard

    std::size_t aliveDrones() const {
        std::size_t n = 0;
        for (const Drone& d : m_drones) n += d.alive ? 1u : 0u;
        return n;
    }

    // Charge level 0→1 while a drone is telegraphing (rises across its wind-up),
    // else 0. The render layer flares the drone by this so the *audio* tell has a
    // matching *visual* tell; both variants share one definition.
    static float chargeGlow01(const Drone& d) {
        if (d.state != DroneState::Telegraph) return 0.0f;
        const float dur =
            (d.variant == DroneVariant::Buzzsaw) ? kLungeTelegraph : kMarksmanTelegraph;
        return dur > 0.0f ? glm::clamp(d.stateTimer / dur, 0.0f, 1.0f) : 0.0f;
    }

private:
    void updateMarksman(std::size_t i, Drone& d, float t, float dt,
                        const glm::vec3& chest, const Input& in) {
        // Hover continues regardless of state (the drone bobs while it charges).
        d.position = d.anchor +
            d.hoverScale * glm::vec3(std::sin(t * 0.8f + d.phase) * 0.7f,
                      std::sin(t * 1.3f + d.phase * 2.0f) * 0.3f,
                      std::sin(t * 0.5f + d.phase) * 0.4f);

        // Two-beat cycle so ranged attacks are *readable*, not instant (§2.2):
        //   Idle  → count down; central admission starts charging at step end
        //   Telegraph → charge (whine + glow) for kMarksmanTelegraph, then fire
        if (d.state == DroneState::Telegraph) {
            d.stateTimer += dt;
            if (d.stateTimer >= kMarksmanTelegraph) {
                const auto slot = d.reservedBolt;
                const bool owns = !m_config.useAttackToken ||
                    (m_schedule.actor() == i && m_schedule.bolt() == slot && !m_schedule.launched());
                const bool fired = owns && spawnBolt(static_cast<int>(i), slot, d.position, chest, in);
                d.reservedBolt = AttackScheduleState::kNone;
                if (fired && m_config.useAttackToken) {
                    (void)m_schedule.launch(i, slot); // ownership checked before publication
                } else if (!fired) {
                    m_exposure.finish(d.attack, AttackEnd::Cancelled);
                    if (slot < kMaxBolts) m_bolts[slot].reserved = false;
                    releaseToken(static_cast<int>(i));
                }
                d.shootIn = kShootMinSeconds +
                            rand01() * (kShootMaxSeconds - kShootMinSeconds);
                d.state = DroneState::Idle;
                d.stateTimer = 0.0f;
            }
            return;
        }

        d.shootIn -= dt;
        d.shootIn = glm::max(0.0f, d.shootIn);
    }

    void updateBuzzsaw(std::size_t i, Drone& d, float t, float dt,
                       const glm::vec3& head, const Input& in, Events& ev) {
        switch (d.state) {
        case DroneState::Idle: {
            d.position = d.anchor +
                glm::vec3(std::sin(t * 0.6f + d.phase) * 0.25f, 0.0f,
                          std::sin(t * 0.9f + d.phase) * 0.25f);
            d.stateTimer += dt;
            d.stateTimer = glm::min(d.stateTimer, kLungeIdleMin);
            break;
        }
        case DroneState::Telegraph: {
            d.stateTimer += dt;
            if (d.stateTimer >= kLungeTelegraph) {
                const glm::vec3 to = head - d.position;
                const float len = glm::length(to);
                d.lungeVel = (len > 1.0e-4f ? to / len : glm::vec3(0, 0, -1)) * kLungeSpeed;
                d.state = DroneState::Lunging;
                m_exposure.launch(d.attack, attackBearing(in, d.position));
                d.stateTimer = 0.0f;
                m_cues.push_back({CueId::BuzzsawLunge, d.position});  // the commit whoosh
            }
            break;
        }
        case DroneState::Lunging: {
            const glm::vec3 lungeStart = d.position;
            const float travelDt = glm::min(dt, glm::max(0.0f, kLungeTimeout - d.stateTimer));
            if (travelDt <= 0.0f) {
                m_exposure.finish(d.attack, AttackEnd::Resolved, AttackResolution::Miss);
                d.state = DroneState::Recovering;
                d.stateTimer = 0.0f;
                releaseToken(static_cast<int>(i));
                break;
            }
            MeleeSphereContactInput contactInput;
            contactInput.bodyStart = lungeStart;
            contactInput.bodyEnd = lungeStart + d.lungeVel * travelDt;
            contactInput.previousHead = m_previousHead;
            contactInput.head = head;
            contactInput.headHistoryValid = m_headHistoryValid;
            contactInput.bladeMotion = in.saberImpactMotion;
            contactInput.bladeMotionProvided = in.saberImpactMotionProvided;
            contactInput.blade = in.saber;
            contactInput.bladeValid = in.saberValid;
            contactInput.mode = in.saberContactMode;
            contactInput.endFraction = travelDt / dt;
            d.meleeContact = queryMeleeSphereContact(contactInput);
            if (d.meleeContact.kind == MeleeContactKind::Unresolved ||
                d.meleeContact.kind == MeleeContactKind::InvalidInput) {
                ++m_contactQueryAborts;
                m_exposure.finish(d.attack, AttackEnd::Cancelled);
                d.travelHistoryValid = false;
                d.state = DroneState::Recovering;
                d.stateTimer = 0.0f;
                releaseToken(static_cast<int>(i));
                break;
            }
            d.position = d.meleeContact.bodyPosition;
            // Early stopping is piecewise motion. The existing return-bolt
            // adapter accepts only whole-step linear history; degrade to its
            // endpoint query rather than stretch this shortened path in time.
            d.travelHistoryValid = d.meleeContact.kind == MeleeContactKind::None &&
                                   contactInput.endFraction == 1.0f;
            d.stateTimer += dt * (d.meleeContact.kind == MeleeContactKind::None
                ? contactInput.endFraction : d.meleeContact.timeFraction);
            if (d.meleeContact.kind == MeleeContactKind::Blade) {
                // Retain the dormant campaign's ungraded interception outcome.
                // Exact cut traversal/quality and halves are a later transaction.
                m_exposure.finish(d.attack, AttackEnd::Resolved, AttackResolution::Intercept); // ungraded, not clean cutting
                killDrone(d);
                ++ev.contactKills;
                releaseToken(static_cast<int>(i));
                break;
            }
            if (d.meleeContact.kind == MeleeContactKind::Head) {
                m_exposure.finish(d.attack, AttackEnd::Resolved, AttackResolution::Player);
                ++m_hitsTaken;
                ++ev.playerHits;
                ++ev.playerHitsLunge;
                m_cues.push_back({CueId::PlayerHit, d.meleeContact.point});
                d.state = DroneState::Recovering;
                d.stateTimer = 0.0f;
                releaseToken(static_cast<int>(i));
                break;
            }
            if (travelDt < dt || d.stateTimer >= kLungeTimeout) {
                m_exposure.finish(d.attack, AttackEnd::Resolved, AttackResolution::Miss);
                d.state = DroneState::Recovering;
                d.stateTimer = 0.0f;
                releaseToken(static_cast<int>(i));
            }
            break;
        }
        case DroneState::Recovering: {
            d.stateTimer += dt;
            d.position = glm::mix(d.position, d.anchor,
                                  glm::clamp(4.0f * dt, 0.0f, 1.0f));
            if (d.stateTimer >= kLungeRecover) {
                d.state = DroneState::Idle;
                d.stateTimer = 0.0f;
            }
            break;
        }
        }
    }

    // B2c2b: exact research phases are subdivided on the ONE accepted rules
    // clock. Rev->Dash and Dash->Recover cannot steal the preceding substep's
    // tracking or body motion. A physical Dash terminal remains pending until
    // returned armor consumes the complete moving/frozen trajectory.
    void updateBuzzsawExact(std::size_t i, Drone& d, float t, float dt,
                            const glm::vec3& head, const Input& in, Events& ev) {
        (void)i;
        (void)ev;
        const auto initial = d.state == DroneState::Telegraph ? MeleeRotorPhase::Rev :
                             d.state == DroneState::Lunging ? MeleeRotorPhase::Dash :
                             d.state == DroneState::Recovering ? MeleeRotorPhase::Recover :
                                                                 MeleeRotorPhase::Hover;
        d.meleePhaseStep = planMeleePhaseStep(initial, double(d.stateTimer), double(dt),
            double(kLungeTelegraph), double(kLungeTimeout), double(kLungeRecover));
        d.solidTrajectory = {};
        d.solidStepMotionValid = false;
        // The previous pose is saved for rollback if contact evidence is
        // unavailable. Rebase the unwrapped rotor only at an accepted boundary.
        MeleeSolidPose pose = d.solidPose;
        pose.position = glm::dvec3(d.previousPosition);
        pose.rotorAngle = std::isfinite(pose.rotorAngle)
            ? std::remainder(pose.rotorAngle, MeleeSolidGeometry::kTwoPi) : 0.0;
        d.solidStepMotion.previous = pose;
        const bool continuous = d.solidPoseHistoryValid &&
            double(dt) <= MeleeRotorPolicy::kMaxContinuousStepSeconds &&
            finiteMeleeVector(pose.position) &&
            glm::length(d.solidPose.position - pose.position) <= 0.001 &&
            std::isfinite(pose.rotorAngle);
        d.solidObservation = {};
        d.solidObservation.sampled = true; // same solid rendered as simulated
        d.solidObservation.phase = initial;
        d.travelHistoryValid = false; // never reuse a multi-phase spherical sweep
        if (!d.meleePhaseStep.valid) {
            d.solidPoseHistoryValid = false;
            d.meleePending.kind = MeleePendingKind::CancelUncertain;
            d.meleePending.actorLifetime = d.actorLifetime;
            d.meleePending.attackId = d.attack.id;
            d.state = DroneState::Lunging; // deferred single cancellation owner
            return;
        }

        bool dashLaunched = initial == MeleeRotorPhase::Dash;
        bool sawDash = false;
        bool dashTimedOut = false;
        bool cancelled = false;
        bool stopped = false;
        bool afterRecover = false;
        auto launchDash = [&](double fraction) noexcept {
            // A committed aim must use the head at the actual phase boundary,
            // not the accepted step's future endpoint. A source discontinuity
            // cannot create a fabricated dash direction or attack launch.
            if (!continuous || !m_headHistoryValid ||
                d.attack.phase != AttackPhase::Charging) return false;
            const glm::vec3 target = glm::mix(m_previousHead, head, float(fraction));
            const glm::vec3 delta = target - d.position;
            const float len = glm::length(delta);
            if (!finiteSaberVector(target) || !std::isfinite(len)) return false;
            d.lungeVel = (len > 1.0e-4f ? delta / len : glm::vec3(0, 0, -1)) * kLungeSpeed;
            m_exposure.launch(d.attack, sampleAttackBearing(d.position, target,
                in.exposureRight, in.exposureForward, in.exposureFrameValid));
            if (d.attack.phase != AttackPhase::Launched) return false;
            m_cues.push_back({CueId::BuzzsawLunge, d.position});
            // A new attack cannot inherit an older core-traversal candidate.
            d.meleeCutTrace = {};
            return true;
        };
        auto stageDash = [&]() noexcept {
            d.meleePending.actorLifetime = d.actorLifetime;
            d.meleePending.attackId = d.attack.id;
            d.meleePending.kind = MeleePendingKind::Continue;
            sawDash = true;
        };
        if (initial == MeleeRotorPhase::Dash && d.attack.phase != AttackPhase::Launched)
            cancelled = true;
        if (initial == MeleeRotorPhase::Dash &&
            d.meleePhaseStep.spans[0].phase != MeleeRotorPhase::Dash) {
            // Expired at the step start: preserve the zero-time timeout and
            // consume the remainder as recovery (not a fictitious dash).
            stageDash();
            d.meleePending.kind = MeleePendingKind::Timeout;
            dashTimedOut = true;
            if (!d.meleeTimeline.append({MeleeTimelineKind::DashTimeout, 0.0, 0.0}))
                cancelled = true;
        }
        for (std::size_t k = 0; k < d.meleePhaseStep.count && !cancelled && !stopped; ++k) {
            const auto& span = d.meleePhaseStep.spans[k];
            const double spanSeconds = (span.endFraction - span.beginFraction) * double(dt);
            if (span.phase == MeleeRotorPhase::Dash && !dashLaunched) {
                if (!launchDash(span.beginFraction)) { cancelled = true; break; }
                dashLaunched = true;
            }
            if (span.phase == MeleeRotorPhase::Dash && !sawDash) stageDash();
            MeleeSolidMotion part{};
            part.previous = pose;
            part.beginFraction = span.beginFraction;
            part.endFraction = span.endFraction;
            part.continuous = continuous;
            switch (span.phase) {
            case MeleeRotorPhase::Hover:
                if (!afterRecover && initial == MeleeRotorPhase::Hover) {
                    d.position = d.anchor + glm::vec3(
                        std::sin(t * 0.6f + d.phase) * 0.25f, 0.0f,
                        std::sin(t * 0.9f + d.phase) * 0.25f);
                } // Immediately following Recover, hold position until next step.
                break;
            case MeleeRotorPhase::Rev:
                break; // Authored rev is stationary while the rotor accelerates.
            case MeleeRotorPhase::Dash:
                d.position += d.lungeVel * float(spanSeconds);
                break;
            case MeleeRotorPhase::Recover:
                d.position = glm::mix(d.position, d.anchor,
                    glm::clamp(4.0f * float(spanSeconds), 0.0f, 1.0f));
                afterRecover = true;
                break;
            }
            part.current = pose;
            part.current.position = glm::dvec3(d.position);
            part.current.rotorAngle = pose.rotorAngle + meleeRotorAdvance(
                span.phase, span.timerAtBeginSeconds, spanSeconds,
                double(kLungeTelegraph));
            if (span.phase == MeleeRotorPhase::Rev) {
                const double acceleration = (MeleeRotorPolicy::kRevFullRadiansPerSecond -
                    MeleeRotorPolicy::kRevStartRadiansPerSecond) / double(kLungeTelegraph);
                part.rotorAccelerationTerm = 0.5 * acceleration * spanSeconds * spanSeconds;
            }
            if (!finiteMeleeVector(part.current.position) ||
                !std::isfinite(part.current.rotorAngle)) { cancelled = true; break; }
            // Optional B2b research observations remain readable in Hover,
            // Rev and Recover; only the committed Dash can own game outcomes.
            if (span.phase != MeleeRotorPhase::Dash &&
                m_config.observeMeleeSolids && !sawDash) {
                const SaberImpactMotion* blade = in.saberImpactMotionProvided
                    ? &in.saberImpactMotion : nullptr;
                d.solidObservation = observeMeleeSolidStep(part, span.phase,
                    blade, in.saberValid, in.saberContactMode,
                    glm::dvec3(m_previousHead), glm::dvec3(head),
                    in.headTracked, m_headHistoryValid);
            }
            if (span.phase == MeleeRotorPhase::Dash) {
                if (!continuous || !m_headHistoryValid || !in.saberValid ||
                    !in.saberImpactMotionProvided || !in.saberImpactMotion.available()) {
                    cancelled = true; break;
                }
                d.solidObservation = observeMeleeSolidStep(part, MeleeRotorPhase::Dash,
                    &in.saberImpactMotion, true, in.saberContactMode,
                    glm::dvec3(m_previousHead), glm::dvec3(head),
                    in.headTracked, m_headHistoryValid);
                const auto decision = decideMeleeExactContact(
                    MeleeRotorPhase::Dash, d.solidObservation);
                if (decision.action == MeleeExactAction::CancelUncertain) {
                    cancelled = true; break;
                }
                if (decision.contact()) {
                    const bool headContact = decision.action == MeleeExactAction::PlayerContact;
                    const auto& witness = headContact ? d.solidObservation.head :
                                                        d.solidObservation.blade;
                    const auto kind = headContact ? MeleeTimelineKind::HeadContact :
                        decision.action == MeleeExactAction::StopCoreUngraded ?
                            MeleeTimelineKind::BladeCore : MeleeTimelineKind::BladeAssisted;
                    if (!d.meleeTimeline.append({kind, witness.timeLower, witness.timeUpper}) ||
                        decision.contactFraction < span.beginFraction ||
                        decision.contactFraction > span.endFraction) {
                        cancelled = true; break;
                    }
                    d.meleePending.kind = MeleePendingKind::Contact;
                    d.meleePending.decision = decision;
                    part.current = decision.pose;
                    part.endFraction = decision.contactFraction;
                    if (part.endFraction > part.beginFraction &&
                        !d.solidTrajectory.append(part)) { cancelled = true; break; }
                    pose = decision.pose;
                    d.position = glm::vec3(pose.position);
                    if (decision.contactFraction < 1.0) {
                        MeleeSolidMotion frozen{};
                        frozen.previous = frozen.current = pose;
                        frozen.continuous = continuous;
                        frozen.beginFraction = decision.contactFraction;
                        frozen.endFraction = 1.0;
                        if (!d.solidTrajectory.append(frozen)) { cancelled = true; break; }
                    }
                    stopped = true;
                    break;
                }
            }
            if (!d.solidTrajectory.append(part)) { cancelled = true; break; }
            pose = part.current;
            if (span.phase == MeleeRotorPhase::Dash &&
                span.timerAtBeginSeconds + spanSeconds >= double(kLungeTimeout) - 1.0e-8) {
                dashTimedOut = true;
                d.meleePending.kind = MeleePendingKind::Timeout;
                if (!d.meleeTimeline.append({MeleeTimelineKind::DashTimeout,
                                            span.endFraction, span.endFraction})) {
                    cancelled = true; break;
                }
            }
        }
        // Rev finishes exactly at the endpoint: publish the Dash start there,
        // without inventing movement/contact during the preceding Rev substep.
        if (!cancelled && !dashLaunched && d.meleePhaseStep.endPhase == MeleeRotorPhase::Dash) {
            if (!launchDash(1.0)) cancelled = true;
            else dashLaunched = true;
        }
        if (cancelled || !d.solidTrajectory.complete()) {
            d.meleePending.actorLifetime = d.actorLifetime;
            d.meleePending.attackId = d.attack.id;
            d.meleePending.kind = MeleePendingKind::CancelUncertain;
            d.solidTrajectory = {}; // no invented swept armor evidence
            d.solidPoseHistoryValid = false;
            d.state = DroneState::Lunging; // single deferred cancellation below
            return;
        }
        d.solidPose = pose;
        // An accepted endpoint establishes the next step's predecessor even
        // when this step began without one (new actor or reference break).
        d.solidPoseHistoryValid = !stopped && finiteMeleeVector(pose.position) &&
            std::isfinite(pose.rotorAngle);
        if (sawDash) {
            // The single terminal ticket is committed after returned bolts.
            // The post-timeout recovery phase has nevertheless already consumed
            // exactly its fractional share of this step's kinematic time.
            d.state = DroneState::Lunging;
            if (dashTimedOut) {
                d.meleePending.kind = MeleePendingKind::Timeout;
                d.meleePending.afterTimeoutPhase = d.meleePhaseStep.endPhase;
                d.meleePending.afterTimeoutTimerSeconds = d.meleePhaseStep.endTimerSeconds;
            } else if (!stopped) {
                d.stateTimer = float(d.meleePhaseStep.endTimerSeconds);
            }
        } else {
            d.state = d.meleePhaseStep.endPhase == MeleeRotorPhase::Rev ? DroneState::Telegraph :
                      d.meleePhaseStep.endPhase == MeleeRotorPhase::Recover ? DroneState::Recovering :
                      d.meleePhaseStep.endPhase == MeleeRotorPhase::Dash ? DroneState::Lunging :
                                                                         DroneState::Idle;
            d.stateTimer = float(d.meleePhaseStep.endTimerSeconds);
        }
    }

    // Commit after returned shots have used the staged exact body, and before
    // the endpoint's next attack admission. One actor ticket can have exactly
    // one terminal result. Armor event(s) are independent projectile outcomes;
    // their chronology is retained but cannot preempt a head contact without
    // an authored physical stun/kill policy (neither exists here).
    // C1/C2 research: read-only post-contact source samples and geometry
    // proposals, never another attack outcome or scoring authority.
    void advanceMeleeCutTrace(Drone& d, const Input& in) noexcept {
        auto& trace = d.meleeCutTrace;
        if (!trace.active()) return;
        const auto& motion = in.saberImpactMotion;
        if (trace.actorLifetime != d.actorLifetime || trace.attackId != d.attack.id ||
            !in.saberValid || !in.saberSweepValid ||
            !in.saberImpactMotionProvided || !motion.available() ||
            motion.timeBasis != trace.timeBasis ||
            !std::isfinite(motion.poseDeltaSeconds) || motion.poseDeltaSeconds <= 0.0f ||
            double(in.dt) > MeleeRotorPolicy::kMaxContinuousStepSeconds ||
            !d.solidTrajectory.complete() ||
            d.meleePending.kind != MeleePendingKind::None ||
            glm::length(d.solidStepMotion.previous.position - trace.lastBodyPose.position) > 1.0e-4) {
            trace.breakContinuity();
            return;
        }
        MeleeSolidPose bodyBefore = d.solidStepMotion.previous;
        MeleeSolidPose traceBefore = trace.lastBodyPose;
        if (!normalizeMeleeSolidPose(bodyBefore) || !normalizeMeleeSolidPose(traceBefore) ||
            std::abs(glm::dot(bodyBefore.orientation, traceBefore.orientation)) < 1.0 - 1.0e-6) {
            trace.breakContinuity();
            return;
        }
        // Sample only the admitted endpoint. Intermediate crossings between
        // accepted tracking samples stay unknown, never synthesized.
        trace.observe(motion.current, d.solidPose,
                      trace.observedSourceSeconds + double(motion.poseDeltaSeconds),
                      true, &d.solidTrajectory);
    }

    void commitExactMeleeDashes(const Input& in, Events& ev) {
        for (std::size_t i = 0; i < m_drones.size(); ++i) {
            Drone& d = m_drones[i];
            if (d.variant != DroneVariant::Buzzsaw || !d.alive) continue;
            const MeleePendingStep pending = d.meleePending;
            d.meleeTimeline.seal();
            if (pending.kind == MeleePendingKind::None) continue;
            const bool validOwner = pending.actorLifetime == d.actorLifetime &&
                pending.attackId == d.attack.id && d.state == DroneState::Lunging;
            const bool cancelled = !validOwner || d.meleeTimeline.overflow ||
                pending.kind == MeleePendingKind::CancelUncertain;
            if (cancelled) {
                ++m_contactQueryAborts;
                m_exposure.finish(d.attack, AttackEnd::Cancelled);
                // Never publish the tentative lunge motion as accepted travel.
                d.position = d.previousPosition;
                d.solidPose = d.solidStepMotion.previous;
                d.solidPoseHistoryValid = false;
                d.solidStepMotionValid = false;
                d.travelHistoryValid = false;
                d.state = DroneState::Recovering;
                d.stateTimer = 0.0f;
                releaseToken(static_cast<int>(i));
            } else if (pending.kind == MeleePendingKind::Contact) {
                const auto& decision = pending.decision;
                d.position = glm::vec3(decision.pose.position);
                d.solidPose = decision.pose;
                // The exact solver's contact pose is the accepted terminal
                // simulated body at this step's endpoint: the remaining phase
                // trajectory was frozen. Preserve that valid predecessor for
                // the following Recover interval and source-sweep model.
                // The LEGACY spherical travel predecessor stays invalid: it
                // must never sweep from the precontact position through a
                // stopped buzzsaw. A tracking gap still separately invalidates
                // the source trace on the next accepted step.
                d.solidPoseHistoryValid = d.solidTrajectory.complete() &&
                    !d.meleeTimeline.overflow &&
                    finiteMeleeVector(decision.pose.position) &&
                    std::isfinite(decision.pose.rotorAngle);
                d.travelHistoryValid = false;
                if (decision.action == MeleeExactAction::PlayerContact) {
                    m_exposure.finish(d.attack, AttackEnd::Resolved, AttackResolution::Player);
                    ++m_hitsTaken;
                    ++ev.playerHits;
                    ++ev.playerHitsLunge;
                    m_cues.push_back({CueId::PlayerHit, glm::vec3(decision.point)});
                } else {
                    // Physical core and assisted contacts are ungraded stops.
                    // Short purple feedback shows interception without giving
                    // physical severance credit or affecting the cut model.
                    d.stoppedUngradedColorSeconds = kUngradedStopColorSeconds;
                    d.ungradedStopCuePending = true;
                    m_exposure.finish(d.attack, AttackEnd::Resolved,
                        decision.action == MeleeExactAction::StopCoreUngraded
                            ? AttackResolution::InterceptCore : AttackResolution::InterceptAssisted);
                    // Only a witnessed shell-part physical core touch can
                    // begin a shell traversal candidate. Knife-only/assisted
                    // contacts cannot acquire shell penetration credit.
                    const auto& blade = d.solidObservation.blade;
                    const auto& motion = in.saberImpactMotion;
                    if (decision.action == MeleeExactAction::StopCoreUngraded &&
                        d.solidObservation.kind == MeleeSolidObservationKind::BladeCore &&
                        blade.witness.part == 0 && blade.physicalCoreOverlap &&
                        in.saberSweepValid && in.saberImpactMotionProvided &&
                        motion.available()) {
                        auto& trace = d.meleeCutTrace;
                        trace.begin(d.actorLifetime, pending.attackId,
                                    blade.witness.segmentFraction, decision.pose, motion.timeBasis);
                        if (trace.active()) {
                            d.cutFollowup = m_exposure.beginCutFollowup(d.attack);
                            // A genuine source predecessor may establish an
                            // outside entry anchor. A synthesized contact pose
                            // cannot serve as that accepted endpoint.
                            if (d.solidTrajectory.complete() &&
                                d.solidTrajectory.segments[0].continuous)
                                trace.seedAcceptedPreContact(motion.previous,
                                    d.solidTrajectory.segments[0].previous,
                                    -decision.contactFraction * double(motion.poseDeltaSeconds));
                            const double first = decision.contactFraction;
                            const double tail = 1.0 - first;
                            // Bounded observed pose evaluations after contact.
                            // The solid stopped at the witnessed contact pose;
                            // the full admitted saber pose interval is retained.
                            for (unsigned j = 0; j <= 3 && trace.active(); ++j) {
                                if (j != 0 && tail <= 1.0e-10) break;
                                const double alpha = double(j) / 3.0;
                                const double timeFraction = first + tail * alpha;
                                const bool acceptedSourceEndpoint = timeFraction <= 1.0e-10 ||
                                                                    timeFraction >= 1.0 - 1.0e-10;
                                trace.observe(interpolateMeleeCutGrip(motion, timeFraction),
                                    decision.pose, tail * alpha * double(motion.poseDeltaSeconds),
                                    acceptedSourceEndpoint,
                                    acceptedSourceEndpoint ? &d.solidTrajectory : nullptr);
                            }
                        }
                    }
                }
                d.state = DroneState::Recovering;
                d.stateTimer = 0.0f;
                releaseToken(static_cast<int>(i));
            } else if (pending.kind == MeleePendingKind::Timeout) {
                m_exposure.finish(d.attack, AttackEnd::Resolved, AttackResolution::Miss);
                d.state = pending.afterTimeoutPhase == MeleeRotorPhase::Hover
                    ? DroneState::Idle : DroneState::Recovering;
                d.stateTimer = float(pending.afterTimeoutTimerSeconds);
                releaseToken(static_cast<int>(i));
            }
            d.meleePending = {};
        }
    }

    // Source-conditioned end states are research observations, not technique
    // grades. A terminal follow-up stays attached to its *original* resolved
    // attack ticket. This never increments the attack-resolution histogram.
    [[nodiscard]] static AttackCutFollowupOutcome cutFollowupOutcome(
        MeleeCutObservationVerdict verdict) noexcept {
        switch (verdict) {
        case MeleeCutObservationVerdict::ContinuityLost:
            return AttackCutFollowupOutcome::ContinuityLost;
        case MeleeCutObservationVerdict::ExpiredUngraded:
            return AttackCutFollowupOutcome::ExpiredUngraded;
        case MeleeCutObservationVerdict::CapacityExceeded:
            return AttackCutFollowupOutcome::CapacityExceeded;
        case MeleeCutObservationVerdict::SameSideWithdrawal:
            return AttackCutFollowupOutcome::SameSideWithdrawal;
        case MeleeCutObservationVerdict::SeparationUnresolved:
            return AttackCutFollowupOutcome::SeparationUnresolved;
        case MeleeCutObservationVerdict::ModeledOppositeSideInconsistent:
            return AttackCutFollowupOutcome::ModeledInconsistent;
        case MeleeCutObservationVerdict::ModeledOppositeSideUnderresolved:
            return AttackCutFollowupOutcome::ModeledUnderresolved;
        default:
            return AttackCutFollowupOutcome::Interrupted;
        }
    }
    void closeCutFollowup(Drone& d, AttackCutFollowupOutcome outcome) noexcept {
        m_exposure.finishCutFollowup(d.cutFollowup, outcome);
    }
    // C2c3: evaluate AFTER returned bolts and exact-dash contact commits. A
    // model qualification must pass the same cold C2c1 geometry gate before
    // color-only arcade mutation. The event ledger records exactly one typed
    // terminal result even if the mode disables arcade cut commitment.
    void commitModeledArcadeCuts(Events& ev) {
        if (m_config.meleeAuthority != MeleeCollisionAuthority::ExactSolidsResearch)
            return;
        for (std::size_t i = 0; i < m_drones.size(); ++i) {
            Drone& d = m_drones[i];
            if (!d.alive || d.variant != DroneVariant::Buzzsaw || d.attack.id == 0 ||
                d.modeledCutReviewedAttackId == d.attack.id) continue;
            const auto assessment = assessMeleeCutTrace(d.meleeCutTrace);
            if (!assessment.terminal() || assessment.actorLifetime != d.actorLifetime ||
                assessment.attackId != d.attack.id) continue;
            if (!assessment.boundedModeledPreviewEligible()) {
                closeCutFollowup(d, cutFollowupOutcome(assessment.verdict));
                d.modeledCutReviewedAttackId = d.attack.id;
                continue;
            }
            if (m_config.modeledCutRule != MeleeModeledCutRule::ResearchArcadeColorCommit) {
                closeCutFollowup(d, AttackCutFollowupOutcome::QualifiedNoArcade);
                d.modeledCutReviewedAttackId = d.attack.id;
                continue;
            }
            // The candidate's phase/timeline may seal later than its source
            // trace. A pending result is not an unsuccessful cut attempt.
            if (d.meleePending.kind != MeleePendingKind::None ||
                !d.solidPoseHistoryValid || !d.solidTrajectory.complete() ||
                !d.meleeTimeline.sealed || d.meleeTimeline.overflow) continue;
            const auto admission = modeledCutAdmission(i,
                MeleeModeledCutRule::ResearchArcadeCandidate,
                kModeledCutVirtualShellMassKg);
            d.modeledCutReviewedAttackId = d.attack.id;
            if (!admission.candidate() || admission.actorLifetime != d.actorLifetime ||
                admission.attackId != d.attack.id) {
                closeCutFollowup(d, AttackCutFollowupOutcome::QualifiedNotAdmitted);
                continue;
            }
            // A Basic cut cannot evade its block's one-shot follow-up
            // accounting. Non-Basic hosts may have no Basic block; that case
            // intentionally has no per-block cut receipt.
            if (d.attack.blockIndex != 0 && !d.cutFollowup.open) continue;
            // Color-only kill and typed follow-up commit are one actor-owned
            // transaction. No fragments or second contact solver are spawned.
            closeCutFollowup(d, AttackCutFollowupOutcome::ArcadeModeledCommitted);
            killDrone(d, &admission);
            releaseToken(static_cast<int>(i));
            ++m_modeledCutKills;
            ++ev.modeledCutKills;
        }
    }

    // Prepare the one accepted-interval rotor/solid record after kinematic
    // proposal. Legacy consumes it for read-only observation; exact research
    // uses its contact candidates before committing a dash outcome.
    // Legacy sphere phase changes occur at interval boundaries; research
    // phases are subdivided separately above. A shortened lunge
    // covers only its physical travel prefix; it does not borrow the remaining
    // head/grip motion or invent a return trajectory after contact/timeout.
    void advanceMeleeSolidObservation(Drone& d, DroneState phaseAtBegin,
                                      float timerAtBegin, const Input& in) noexcept {
        const auto phase = phaseAtBegin == DroneState::Telegraph ? MeleeRotorPhase::Rev :
                           phaseAtBegin == DroneState::Lunging ? MeleeRotorPhase::Dash :
                           phaseAtBegin == DroneState::Recovering ? MeleeRotorPhase::Recover :
                                                                     MeleeRotorPhase::Hover;
        double endFraction = 1.0;
        if (phaseAtBegin == DroneState::Lunging) {
            const double allowed = std::max(0.0, double(kLungeTimeout) - double(timerAtBegin));
            endFraction = std::min(1.0, allowed / double(in.dt));
            if (d.meleeContact.kind == MeleeContactKind::Blade ||
                d.meleeContact.kind == MeleeContactKind::Head)
                endFraction = std::min(endFraction, double(d.meleeContact.timeFraction));
            else if (d.meleeContact.kind == MeleeContactKind::Unresolved ||
                     d.meleeContact.kind == MeleeContactKind::InvalidInput)
                endFraction = 0.0;  // never extrapolate a cancelled lunge
        }
        // Rebase only at an accepted interval boundary. Keep the angle unwrapped
        // over this step so a full rotor revolution cannot disappear in slerp.
        const double previousAngle = std::isfinite(d.solidPose.rotorAngle)
            ? std::remainder(d.solidPose.rotorAngle, MeleeSolidGeometry::kTwoPi)
            : 0.0;
        const double stepSeconds = double(in.dt) * endFraction;
        const double advance = meleeRotorAdvance(
            phase, double(timerAtBegin), stepSeconds, double(kLungeTelegraph));
        MeleeSolidPose previous = d.solidPose;
        previous.position = glm::dvec3(d.previousPosition);
        previous.rotorAngle = previousAngle;
        MeleeSolidPose current = previous;
        current.position = glm::dvec3(d.position);
        current.rotorAngle = previousAngle + advance;
        const bool continuous = d.solidPoseHistoryValid &&
            double(in.dt) <= MeleeRotorPolicy::kMaxContinuousStepSeconds &&
            finiteMeleeVector(previous.position) &&
            glm::length(d.solidPose.position - previous.position) <= 0.001 &&
            std::isfinite(advance);
        d.solidPose = current;
        d.solidStepMotion = {};
        d.solidStepMotion.previous = previous;
        d.solidStepMotion.current = current;
        d.solidStepMotion.continuous = continuous;
        d.solidStepMotion.beginFraction = 0.0;
        d.solidStepMotion.endFraction = endFraction;
        d.solidStepMotionValid = endFraction > 0.0 &&
            std::isfinite(current.rotorAngle) && finiteMeleeVector(current.position);
        // An early stop, death, reference change or large dt cannot authorize
        // a subsequent whole-step swept body/rotor pose.
        d.solidPoseHistoryValid = endFraction == 1.0 && d.alive &&
            std::isfinite(current.rotorAngle) && finiteMeleeVector(current.position);
        if ((!m_config.observeMeleeSolids &&
             m_config.meleeAuthority != MeleeCollisionAuthority::ExactSolidsResearch) ||
            endFraction <= 0.0 ||
            !std::isfinite(current.rotorAngle) || !finiteMeleeVector(current.position)) return;

        MeleeSolidMotion body;
        body.previous = previous;
        body.current = current;
        body.continuous = continuous;
        body.beginFraction = 0.0;
        body.endFraction = endFraction;
        const SaberImpactMotion* blade = in.saberImpactMotionProvided
            ? &in.saberImpactMotion : nullptr;
        d.solidObservation = observeMeleeSolidStep(
            body, phase, blade, in.saberValid, in.saberContactMode,
            glm::dvec3(m_previousHead), glm::dvec3(in.head),
            in.headTracked, m_headHistoryValid);
    }

    static SaberBoltContact bladeContact(const Input& in, const glm::vec3& start,
                                         const glm::vec3& end, float begin, float finish) {
        SaberContactShape shape;
        shape.mode = in.saberContactMode;
        if (in.saberImpactMotionProvided) {
            const auto& motion = in.saberImpactMotion;
            if (!motion.geometryValid) return {};
            if (!motion.available()) {
                // An anchor supplies only the current sample; it cannot stop a
                // projectile which expired before that sample's rules endpoint.
                if (finish < 1.0f) {
                    SaberBoltContact miss;
                    miss.status = SaberContactStatus::NoContact;
                    return miss;
                }
                return querySaberBoltContact(motion, start, end, shape);
            }
            auto gripAt = [&](float fraction) {
                return SaberGripPose{
                    glm::mix(motion.previous.position, motion.current.position, fraction),
                    glm::slerp(motion.previous.orientation, motion.current.orientation, fraction)};
            };
            return querySaberBoltContact(gripAt(begin), gripAt(finish), start, end, shape);
        }

        // Segment-only hosts have no rigid-pose/motion evidence. Keep current-
        // sample overlap with a geometric normal; do not invent a swept impulse.
        SaberBoltContact contact;
        contact.timeFraction = 1.0f;
        contact.projectileCenter = end;
        if (!finiteSaberVector(end) || !finiteSaberVector(in.saber.base) ||
            !finiteSaberVector(in.saber.tip) || !std::isfinite(in.deflectRadius) ||
            in.deflectRadius < kBoltRadius) return contact;
        contact.status = SaberContactStatus::NoContact;
        if (finish < 1.0f) return contact;
        const glm::vec3 axis = in.saber.tip - in.saber.base;
        const float length2 = glm::dot(axis, axis);
        if (!std::isfinite(length2) || length2 <= 1.0e-12f) return {};
        contact.bladeFraction = glm::clamp(glm::dot(end - in.saber.base, axis) / length2, 0.0f, 1.0f);
        contact.bladeCenterlinePoint = in.saber.base + contact.bladeFraction * axis;
        const glm::vec3 delta = end - contact.bladeCenterlinePoint;
        const float distance = glm::length(delta);
        if (distance > in.deflectRadius) return contact;
        contact.normalValid = distance > 1.0e-7f;
        contact.normal = contact.normalValid ? delta / distance : glm::vec3(0.0f);
        contact.surfacePoint = contact.bladeCenterlinePoint +
            (in.deflectRadius - kBoltRadius) * contact.normal;
        contact.assistedContact = distance > SaberGeometry::kCoreRadius + kBoltRadius;
        contact.status = SaberContactStatus::InitialOverlap;
        return contact;
    }

    static float bladeClearance(const Input& in, const glm::vec3& point) {
        SaberSegment blade = in.saber;
        float radius = in.deflectRadius;
        if (in.saberImpactMotionProvided) {
            SaberContactShape shape;
            shape.mode = in.saberContactMode;
            if (!in.saberImpactMotion.geometryValid) return -1.0f;
            blade = rigidSaberSegmentAt(in.saberImpactMotion.current,
                                       in.saberImpactMotion.current, shape, 0.0f);
            // Rearming is tested at the interval START, before the new swing.
            if (in.saberImpactMotion.available()) {
                blade = rigidSaberSegmentAt(in.saberImpactMotion.previous,
                                           in.saberImpactMotion.previous, shape, 0.0f);
            }
            radius = shape.effectiveBladeRadius() + kBoltRadius;
        }
        return segmentPointDistance(blade, point) - radius;
    }

    void updateBolts(const Input& in, const glm::vec3& head, Events& ev) {
        // Each bolt commits a local candidate. At most one blade impulse and
        // one terminal contact per accepted pose interval, with no bounce loop.
        // Returned shots retain the explicit training rule of player immunity.
        enum class Event { None, AutoGuard, Guard, Blade, Player, Drone, Armor };
        const bool actorContinuity = in.saberImpactMotionProvided
            ? in.saberImpactMotion.available() : in.saberSweepValid;
        const float dt = in.dt;
        for (std::size_t boltSlot = 0; boltSlot < kMaxBolts; ++boltSlot) {
            Bolt& published = m_bolts[boltSlot];
            if (!published.active) continue;
            if (published.spawnPending) { published.spawnPending = false; continue; }
            Bolt b = published;
            if (!finiteSaberVector(b.position) || !finiteSaberVector(b.velocity) ||
                !std::isfinite(b.life)) {
                m_exposure.finish(published.attack, AttackEnd::Cancelled);
                published.active = false;
                ++m_impactResponseAborts;
                continue;
            }
            if (b.life <= 0.0f) {
                m_exposure.finish(published.attack, AttackEnd::Resolved, AttackResolution::Miss);
                published.active = false; continue;
            }
            if (b.bladeContactLatched && in.saberValid &&
                bladeClearance(in, b.position) > SaberImpactPolicy::kSeparationM) {
                b.bladeContactLatched = false;
            }
            const float duration = std::min(dt, b.life);
            const float finish = duration / dt;
            float elapsed = 0.0f;
            unsigned bladeImpulses = 0;
            bool bladeExamined = b.bladeContactLatched;
            for (unsigned segment = 0; segment < 2 && b.active; ++segment) {
                const float remaining = duration - elapsed;
                if (remaining <= 0.0f) break; // never issue a zero-width armor/sweep query
                const float begin = elapsed / dt;
                const glm::vec3 start = b.position;
                const glm::vec3 end = start + b.velocity * remaining;
                if (!finiteSaberVector(end)) {
                    m_exposure.finish(b.attack, AttackEnd::Cancelled);
                    b.active = false; ++m_impactResponseAborts; break;
                }
                Event event = Event::None;
                float first = 1.0f, firstLower = 1.0f;
                std::size_t target = 0;
                double uncertainFrom = 2.0;
                // Research armor witnesses carry narrow time brackets, while
                // the older projectile tests expose a point estimate. Keep
                // earlier disjoint contacts; overlapping *non-point* armor
                // brackets do not establish an order and cancel the bolt.
                // Point ties retain the established guard/blade/player/drone
                // precedence, with armor last. No global guard priority over
                // a geometrically earlier contact.
                auto offerBracket = [&](const ProjectileTravelHit& hit, Event kind,
                                        std::size_t index, float lower, float upper) {
                    if (!hit.valid || !hit.hit) return;
                    if (!std::isfinite(lower) || !std::isfinite(upper) ||
                        lower < 0.0f || upper > 1.0f || lower > upper) {
                        uncertainFrom = 0.0;
                        return;
                    }
                    const float tie = float(MeleeStepChronology::kTieFraction);
                    const bool involvingArmor = event == Event::Armor || kind == Event::Armor;
                    if (event == Event::None ||
                        (involvingArmor ? upper + tie < firstLower : upper < first)) {
                        event = kind; first = upper; firstLower = lower; target = index;
                        return;
                    }
                    if (involvingArmor) {
                        if (first + tie < lower) return;
                        const bool narrow = (upper - lower <= tie) &&
                                            (first - firstLower <= tie);
                        if (narrow && std::abs(upper - first) <= tie) {
                            // A deterministic point tie is allowed; a broad
                            // ambiguous overlap is not silently ranked.
                            if (static_cast<unsigned>(kind) < static_cast<unsigned>(event) ||
                                (kind == event && index < target)) {
                                event = kind; first = upper; firstLower = lower; target = index;
                            }
                        } else {
                            uncertainFrom = std::min(uncertainFrom, double(std::min(lower, firstLower)));
                            if (upper < first) {
                                event = kind; first = upper; firstLower = lower; target = index;
                            }
                        }
                    }
                };
                auto offer = [&](const ProjectileTravelHit& hit, Event kind,
                                 std::size_t index = 0) {
                    offerBracket(hit, kind, index, hit.fraction, hit.fraction);
                };
                if (!b.deflected && in.desktopAutoDeflect && in.headTracked && in.saberValid) {
                    // A bounded protective capsule catches every incoming path
                    // before the player hull, including fast and rear shots.
                    // It does not enlarge or fabricate the visible blade.
                    const SaberSegment hull{glm::vec3(0), glm::vec3(0, -kPlayerCapsuleDrop, 0)};
                    constexpr float kAutoGuardRadius = 0.90f;
                    const glm::vec3 oldHead = actorContinuity && m_headHistoryValid
                        ? m_previousHead : head;
                    offer(queryProjectileCapsuleTravel(
                        start - glm::mix(oldHead, head, begin),
                        end - glm::mix(oldHead, head, finish), hull,
                        kAutoGuardRadius), Event::AutoGuard);
                }
                if (!b.deflected && in.offHandGuardActive) {
                    const bool swept = actorContinuity && m_guardHistoryValid;
                    if (swept) {
                        offer(queryProjectileSphereTravel(start, end,
                            glm::mix(m_previousGuard, in.offHandGuardPosition, begin),
                            glm::mix(m_previousGuard, in.offHandGuardPosition, finish),
                            kOffHandBlockRadius), Event::Guard);
                    } else if (finish == 1.0f) {
                        auto hit = queryProjectileSphereTravel(end, end,
                            in.offHandGuardPosition, in.offHandGuardPosition, kOffHandBlockRadius);
                        hit.fraction = 1.0f;
                        offer(hit, Event::Guard);
                    }
                }
                SaberBoltContact contact;
                if (!bladeExamined && in.saberValid && !in.desktopAutoDeflect) {
                    contact = bladeContact(in, start, end, begin, finish);
                    if (contact.status == SaberContactStatus::InvalidInput ||
                        contact.status == SaberContactStatus::Unresolved) {
                        m_exposure.finish(b.attack, AttackEnd::Cancelled);
                        b.active = false; ++m_contactQueryAborts; break;
                    }
                    offer({true, contact.status == SaberContactStatus::Contact ||
                                  contact.status == SaberContactStatus::InitialOverlap,
                           contact.timeFraction}, Event::Blade);
                }
                if ((!b.deflected || !SaberImpactPolicy::kFriendlyReturnImmune) && in.headTracked) {
                    const bool swept = actorContinuity && m_headHistoryValid;
                    const SaberSegment hull{glm::vec3(0), glm::vec3(0, -kPlayerCapsuleDrop, 0)};
                    if (swept) {
                        offer(queryProjectileCapsuleTravel(
                            start - glm::mix(m_previousHead, head, begin),
                            end - glm::mix(m_previousHead, head, finish), hull,
                            kPlayerHitRadius), Event::Player);
                    } else if (finish == 1.0f) {
                        auto hit = queryProjectileCapsuleTravel(end - head, end - head,
                                                               hull, kPlayerHitRadius);
                        hit.fraction = 1.0f;
                        offer(hit, Event::Player);
                    }
                }
                bool armorUncertain = false;
                if (b.deflected) {
                    for (std::size_t i = 0; i < m_drones.size(); ++i) {
                        const Drone& drone = m_drones[i];
                        if (!drone.alive) continue;
                        if (drone.variant == DroneVariant::Buzzsaw &&
                            m_config.meleeAuthority == MeleeCollisionAuthority::ExactSolidsResearch) {
                            // A returned bolt cannot sphere-kill a bladed, armored
                            // actor in exact mode. Absorb only a witnessed collision
                            // against the same moving solids used by melee contact.
                            if (!drone.solidTrajectory.complete()) {
                                armorUncertain = true;
                                break;
                            }
                            const auto armor = queryMeleeSolidReturnArmor(
                                drone.solidTrajectory, glm::dvec3(start), glm::dvec3(end),
                                double(begin), double(finish), double(kBoltRadius));
                            if (armor.status == MeleeSolidContactStatus::Unavailable ||
                                armor.status == MeleeSolidContactStatus::Unresolved ||
                                armor.status == MeleeSolidContactStatus::InvalidInput) {
                                armorUncertain = true;
                                break;
                            }
                            if (armor.contact()) {
                                const double span = double(finish - begin);
                                const double lo = (armor.timeLower - double(begin)) / span;
                                const double hi = (armor.timeUpper - double(begin)) / span;
                                // The solver's times already use the accepted
                                // whole-step clock. Do not reinterpret piece-2
                                // (frozen after dash contact) as another frame.
                                if (lo < -1.0e-6 || hi > 1.0 + 1.0e-6 || lo > hi) {
                                    armorUncertain = true;
                                    break;
                                }
                                const float lower = float(glm::clamp(lo, 0.0, 1.0));
                                const float upper = float(glm::clamp(hi, 0.0, 1.0));
                                offerBracket({true, true, upper}, Event::Armor, i,
                                             lower, upper);
                            }
                            continue;
                        }
                        if (drone.travelHistoryValid) {
                            offer(queryProjectileSphereTravel(start, end,
                                glm::mix(drone.previousPosition, drone.position, begin),
                                glm::mix(drone.previousPosition, drone.position, finish),
                                kDroneRadius + kBoltRadius), Event::Drone, i);
                        } else if (finish == 1.0f) {
                            auto hit = queryProjectileSphereTravel(end, end,
                                drone.position, drone.position, kDroneRadius + kBoltRadius);
                            hit.fraction = 1.0f;
                            offer(hit, Event::Drone, i);
                        }
                    }
                }
                if (armorUncertain || uncertainFrom <= double(first) +
                                             MeleeStepChronology::kTieFraction) {
                    m_exposure.finish(b.attack, AttackEnd::Cancelled);
                    b.active = false;
                    ++m_contactQueryAborts;
                    break;
                }
                b.position = glm::mix(start, end, first);
                elapsed += remaining * first;
                if (event == Event::None) break;
                if (event == Event::AutoGuard) {
                    // Arcade return along the incoming path; retain projectile
                    // speed/energy, reuse the sole bolt and attack-ticket owner.
                    b.velocity = -b.velocity;
                    b.deflected = true;
                    m_exposure.finish(b.attack, AttackEnd::Resolved, AttackResolution::Blade);
                    ++m_deflections; ++ev.deflections;
                    m_cues.push_back({CueId::BoltDeflect, b.position,
                        2.0f * SaberImpactPolicy::kBoltMassKg * glm::length(b.velocity),
                        b.kineticEnergyJ, false, true, b.kineticEnergyValid});
                    continue;
                }
                if (event == Event::Blade) {
                    bladeExamined = true;
                    b.bladeContactLatched = true;
                    if (!contact.normalValid) {
                        m_exposure.finish(b.attack, AttackEnd::Cancelled);
                        b.active = false; ++m_impactResponseAborts; break;
                    }
                    const auto& motion = in.saberImpactMotion;
                    const bool moving = in.saberImpactMotionProvided && motion.available();
                    const glm::vec3 surfaceVelocity = moving
                        ? motion.surfaceVelocity(contact.surfacePoint, contact.gripPosition)
                        : glm::vec3(0.0f);
                    const auto response = solveSaberImpact(b.velocity, surfaceVelocity, contact.normal);
                    if (response.status == SaberResponseStatus::InvalidInput ||
                        bladeImpulses >= SaberImpactPolicy::kMaxBladeImpulsesPerStep) {
                        m_exposure.finish(b.attack, AttackEnd::Cancelled);
                        b.active = false; ++m_impactResponseAborts; break;
                    }
                    // A separating/tangent touch is not a new impact or reward.
                    if (response.status == SaberResponseStatus::NoImpulse) continue;
                    ++bladeImpulses;
                    b.velocity = response.velocity;
                    b.kineticEnergyJ = response.outgoingEnergyJ;
                    b.kineticEnergyValid = true;
                    b.lastImpulseNs = response.impulseMagnitudeNs;
                    b.position += contact.normal * SaberImpactPolicy::kSeparationM;
                    b.deflected = true;
                    m_exposure.finish(b.attack, AttackEnd::Resolved, AttackResolution::Blade);
                    ++m_deflections; ++ev.deflections;
                    m_cues.push_back({CueId::BoltDeflect, contact.surfacePoint,
                        response.impulseMagnitudeNs, response.outgoingEnergyJ,
                        moving, contact.assistedContact, true});
                    continue;
                }
                if (event == Event::Armor) {
                    // The projectile slot is the sole terminal owner. This
                    // actor-local chronology is a read projection, never a
                    // second damage/kill or ticket authority.
                    const double span = double(finish - begin);
                    const bool recorded = target < m_drones.size() &&
                        m_drones[target].meleeTimeline.append({
                            MeleeTimelineKind::ReturnedArmor,
                            double(begin) + span * double(firstLower),
                            double(begin) + span * double(first),
                            static_cast<std::uint8_t>(boltSlot)});
                    if (!recorded) {
                        m_exposure.finish(b.attack, AttackEnd::Cancelled);
                        b.active = false;
                        ++m_contactQueryAborts;
                        break;
                    }
                }
                b.active = false;
                m_exposure.finish(b.attack, AttackEnd::Resolved,
                    event == Event::Guard ? AttackResolution::Guard :
                    event == Event::Player ? AttackResolution::Player : AttackResolution::Other);
                if (event == Event::Guard) {
                    ++m_offHandBlocks; ++ev.offHandBlocks;
                    m_cues.push_back({CueId::OffHandBlock, b.position});
                } else if (event == Event::Player) {
                    ++m_hitsTaken; ++ev.playerHits;
                    m_cues.push_back({CueId::PlayerHit, b.position});
                } else if (event == Event::Drone) {
                    killDrone(m_drones[target]);
                    releaseToken(static_cast<int>(target));
                    ++ev.deflectKills;
                } else if (event == Event::Armor) {
                    // The projectile is consumed by the exact solid. No drone
                    // death, deflect kill, skill verdict or player-hit credit.
                }
            }
            // Expiry is an interval boundary, after any earlier valid contact.
            b.life = std::max(0.0f, b.life - duration);
            if (b.life == 0.0f) {
                m_exposure.finish(b.attack, AttackEnd::Resolved, AttackResolution::Miss);
                b.active = false;
            }
            published = b;
        }
        // Resolution belongs to the bolt slot, not the shooter. Numerical
        // cancellation, expiry, block, damage or a physical return end hostility.
        if (m_schedule.launched()) {
            const auto slot = m_schedule.bolt();
            if (slot < kMaxBolts && (!m_bolts[slot].active || m_bolts[slot].deflected)) {
                m_schedule.releaseBolt(slot, m_config.tokenCooldown);
            }
        }
    }

    [[nodiscard]] static AttackBearing attackBearing(const Input& in, const glm::vec3& origin) noexcept {
        return sampleAttackBearing(origin, in.head, in.exposureRight,
                                   in.exposureForward, in.exposureFrameValid);
    }

    [[nodiscard]] std::size_t freeBoltSlot() const noexcept {
        for (std::size_t i = 0; i < kMaxBolts; ++i) {
            if (!m_bolts[i].active && !m_bolts[i].reserved) return i;
        }
        return AttackScheduleState::kNone;
    }

    [[nodiscard]] bool admitDrone(std::size_t i, const Input& in) {
        Drone& d = m_drones[i];
        if (!d.alive || d.state != DroneState::Idle || !finiteSaberVector(d.position)) return false;
        const bool ranged = d.variant == DroneVariant::Marksman;
        const bool ready = ranged ? d.shootIn <= 0.0f : d.stateTimer >= kLungeIdleMin;
        if (!ready) return false;
        const auto slot = ranged ? freeBoltSlot() : AttackScheduleState::kNone;
        if (ranged && slot == AttackScheduleState::kNone) return false;
        const auto kind = ranged ? AttackKind::Ranged : AttackKind::Melee;
        if (!m_exposure.canBegin(kind, d.authoredLane, d.actorLifetime)) return false;
        if (m_config.useAttackToken && !m_schedule.admit(i, m_drones.size(), slot)) return false;
        d.attack = m_exposure.begin(kind, d.authoredLane, d.actorLifetime, attackBearing(in, d.position));
        if (ranged) m_bolts[slot].reserved = true;
        d.reservedBolt = slot;
        d.state = DroneState::Telegraph;
        d.stateTimer = 0.0f;
        m_cues.push_back({ranged ? CueId::MarksmanCharge : CueId::BuzzsawRev, d.position});
        return true;
    }

    void admitAttacks(const Input& in) {
        if (m_config.useAttackToken) {
            if (!m_schedule.ready()) return;
            const auto count = m_drones.size();
            auto i = m_schedule.cursor(count);
            // One roster-sized scan: no rejection loop, allocation or RNG.
            // A successful admission moves the cursor beyond that actor.
            for (std::size_t examined = 0; examined < count; ++examined) {
                if (admitDrone(i, in)) return;
                i = i + 1 == count ? 0 : i + 1;
            }
        } else {
            for (std::size_t i = 0; i < m_drones.size(); ++i) (void)admitDrone(i, in);
        }
    }

    [[nodiscard]] bool spawnBolt(int shooter, std::size_t slot,
                                const glm::vec3& from, const glm::vec3& at, const Input& in) {
        if (slot >= kMaxBolts || m_bolts[slot].active || !m_bolts[slot].reserved ||
            !finiteSaberVector(from) || !finiteSaberVector(at)) return false;
        const glm::vec3 spread((rand01() - 0.5f) * 0.24f,
                               (rand01() - 0.5f) * 0.24f,
                               (rand01() - 0.5f) * 0.24f);
        const glm::vec3 dir = at + spread - from;
        const float len = glm::length(dir);
        if (!std::isfinite(len) || len < 1.0e-4f) return false;
        Bolt& b = m_bolts[slot];
        b = {};
        b.position = from;
        b.velocity = dir / len * kBoltSpeed;
        b.life = kBoltLifeSeconds;
        b.shooter = shooter;
        Drone& owner = m_drones[static_cast<std::size_t>(shooter)];
        b.attack = owner.attack;
        owner.attack = {}; // transfer sole mutable ownership before launch
        m_exposure.launch(b.attack, attackBearing(in, from));
        b.active = b.spawnPending = true;
        b.kineticEnergyJ = 0.5f * SaberImpactPolicy::kBoltMassKg * kBoltSpeed * kBoltSpeed;
        b.kineticEnergyValid = true;
        m_cues.push_back({CueId::BoltFire, from});
        return true;
    }

    void killDrone(Drone& d, const MeleeModeledCutAdmission* modeledCut = nullptr) {
        m_exposure.finish(d.attack, AttackEnd::Cancelled);
        if (d.reservedBolt < kMaxBolts) m_bolts[d.reservedBolt].reserved = false;
        d.reservedBolt = AttackScheduleState::kNone;
        d.alive      = false;
        d.respawnIn  = kDroneRespawnSeconds;
        d.state      = DroneState::Idle;
        d.stateTimer = 0.0f;
        d.solidPoseHistoryValid = false;
        d.solidStepMotionValid = false;
        d.solidTrajectory = {};
        d.meleePhaseStep = {};
        d.meleePending = {};
        d.meleeTimeline = {};
        closeCutFollowup(d, AttackCutFollowupOutcome::Interrupted);
        d.meleeCutTrace = {};
        // The bright color is the entire severance PRESENTATION for now.
        // This is not a second actor, collidable debris or a measured cut.
        d.committedModeledCut = modeledCut ? *modeledCut : MeleeModeledCutAdmission{};
        d.modeledCutColorSeconds = modeledCut ? kModeledCutColorSeconds : 0.0f;
        d.stoppedUngradedColorSeconds = 0.0f;
        d.ungradedStopCuePending = false;
        ++m_kills;  // sole destruction path, including deliberately modeled arcade cuts
        m_cues.push_back({modeledCut ? CueId::ModeledArcadeCut
                                     : CueId::DroneDestroyed, d.position});
    }

    void releaseToken(int i) {
        if (i >= 0) m_schedule.releaseActor(static_cast<std::size_t>(i), m_config.tokenCooldown);
    }

    float rand01() {
        m_rng = m_rng * 1664525u + 1013904223u;
        return static_cast<float>(m_rng >> 8) * (1.0f / 16777216.0f);
    }

    void cancelAttackTickets() noexcept {
        for (Drone& d : m_drones) m_exposure.finish(d.attack, AttackEnd::Cancelled);
        for (Bolt& b : m_bolts) m_exposure.finish(b.attack, AttackEnd::Cancelled);
    }

    Config m_config{};
    std::vector<Drone> m_drones;
    std::array<Bolt, kMaxBolts> m_bolts{};
    std::vector<PresentationCue> m_cues;  // presentation signals for the frame
    uint32_t m_deflections   = 0;
    uint32_t m_contactQueryAborts = 0;
    uint32_t m_impactResponseAborts = 0;
    glm::vec3 m_previousHead{0.0f};
    glm::vec3 m_previousGuard{0.0f};
    bool m_headHistoryValid = false;
    bool m_guardHistoryValid = false;
    uint32_t m_hitsTaken     = 0;
    uint32_t m_kills         = 0;
    uint32_t m_modeledCutKills = 0;
    uint32_t m_offHandBlocks = 0;
    AttackScheduleState m_schedule;
    AttackExposureState m_exposure;
    uint32_t m_rng         = 0xBADC0DEu;
};

}  // namespace mdojo
