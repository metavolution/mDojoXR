#pragma once

// BasicGameSystem — the minimal free-play dojo loop.
//
// Kept as `SimpleDojoMode` (the name the contract tests and render bridge pin),
// but now re-expressed on the shared universal components: a CombatArena holds
// the drone/bolt substrate and a SaberController owns the blade + energy. This
// class keeps only what is *its own identity*: two practice target spheres, a
// bounded marksman encounter, explicit training policy/history, hull integrity (HP), and a flow combo — all
// derived deterministically from recorder truth (the arena owns the LCG).
// This stabilizes current-rule evaluation; replay's product contract remains
// motion review rather than historical result reproduction.
//
// The MeTaImmOrTaL combat levels drive the same CombatArena + SaberController,
// which is what makes those components genuinely universal (two real consumers)
// rather than a speculative abstraction.
//
// Consumes TrackingFrame (recorder truth, read-only), produces plain state for
// the render bridge. No renderer or persistence dependencies.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <vector>

#include <glm/glm.hpp>

#include "gameplay/BasicDrillProgress.h"
#include "gameplay/BasicEncounterFrame.h"
#include "gameplay/BasicEncounterRecipe.h"
#include "gameplay/ComboMeter.h"
#include "gameplay/CombatGameSystem.h"
#include "gameplay/SaberController.h"
#include "gameplay/Saber.h"
#include "gameplay/Target.h"
#include "gameplay/combat/CombatArena.h"
#include "movement/MovementCoverage.h"
#include "movement/ReachCoverage.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

class SimpleDojoMode : public CombatGameSystem {
public:
    // Blade geometry lives in SaberController now; re-exported so existing
    // callers (render bridge, tests) keep the same SimpleDojoMode::k… names.
    static constexpr float kBladeRadius    = SaberController::kBladeRadius;
    static constexpr float kBladeLength    = SaberController::kBladeLength;
    static constexpr float kRespawnSeconds = 0.8f;
    static constexpr float kFlashSeconds   = 0.25f;
    // Flow combo is derived feedback (see ComboMeter): any clean hit/deflect
    // extends it; taking a bolt breaks it. Re-exported so the pinned contract
    // test keeps the SimpleDojoMode::kComboTimeoutSeconds name.
    static constexpr float kComboTimeoutSeconds = ComboMeter::kTimeoutSeconds;

    // Presentation/training cadence for Basic free-play. Five clean target
    // cuts make one round, but the cadence never resets or gates authoritative
    // score/combo/termination. It therefore enriches the playable loop without
    // changing the deterministic outcome of an existing canonical session.
    static constexpr uint32_t kPracticeRoundTargetHits = 5;
    static constexpr float kPracticeRoundFlashSeconds = 1.10f;

    // Shared soft curriculum over the same free-play mechanics. These are the
    // neutral baseline goals; BasicDrillPolicy may add bounded per-session
    // focus volume/credits from already-resolved SessionTuning. The drill never
    // gates targets/drones or alters authoritative score/collision/termination.
    static constexpr uint32_t kDrillReachTargetHits = kBasicDrillBaseReachTargetHits;
    static constexpr uint32_t kDrillDefenseActions = kBasicDrillBaseDefenseActions;
    static constexpr uint32_t kDrillMixedTargetHits = kBasicDrillBaseMixedTargetHits;
    static constexpr uint32_t kDrillMixedDefenses = kBasicDrillBaseMixedDefenses;
    static constexpr float kDrillPhaseFlashSeconds = kBasicDrillPhaseFlashSeconds;
    static constexpr float kDrillCompleteFlashSeconds = kBasicDrillCompleteFlashSeconds;

    static constexpr float kMaxHealth  = 100.0f;
    static constexpr float kBoltDamage = 10.0f;
    static constexpr float kMaxEnergy  = SaberController::kMaxEnergy;

    // Standalone-friendly defeat loop. Basic is intentionally endless by
    // default, so zero hull must be a readable temporary setback rather than a
    // dead-but-still-attacked state. Recovery advances only while the world
    // anchor is tracked; no player interaction is accepted during the gap.
    static constexpr float kInitialAttackDelay = 3.00f;
    static constexpr float kPlayerRecoverySeconds = 2.75f;
    static constexpr float kPostRecoveryAttackDelay = 1.25f;
    static constexpr float kPostTrackingResumeAttackDelay = 0.90f;

    // Basic/Quest readability: serialize marksman attack ownership through the
    // CombatArena's already-shared token seam. Two drones still move and remain
    // valid return-bolt targets, but only one may charge/fire at a time. This
    // creates a readable defend/deflect rhythm without a Quest-only AI path.
    static constexpr float kMarksmanInterAttackCooldown = 0.72f;

    // ── Analytics-driven target warping (vision: "turn those gaps into
    // actionable training, dojo, or combat prompts") ─────────────────────
    // On respawn, the authored spawn spot is pulled toward the least-visited
    // cell of the player's reach envelope (ReachCoverage::focusHint). The
    // pull is bounded three ways so the drill stays fair and deterministic:
    // never more than kWarpStrength of the way there, scaled by the hint's
    // warmup confidence, and clamped into the authored play box below.
    // Set kWarpStrength to 0 to switch adaptive placement off entirely.
    static constexpr float kWarpStrength = 0.45f;
    // How far from the head a warped target sits along the focus direction —
    // inside a comfortable saber reach (0.80 m blade + arm), demanding motion
    // without demanding a step.
    static constexpr float kWarpReachM = 1.05f;
    // Cross-session gain: when the previous session's weakest pillar was reach
    // (SessionTuning::reachEmphasis → 1), the warp pulls this much harder toward
    // cold zones. Bounded so even full emphasis stays a fair drill: at 1.0 the
    // effective strength is 0.45·(1+0.6) = 0.72, still short of a full snap.
    static constexpr float kReachEmphasisGain = 0.6f;
    static constexpr float kSymmetryEmphasisGain = 0.6f;
    // A smoothness-focused run only rewards motion that has cleared the
    // analytics-owned verdict gate. This is intentionally well above the
    // "jerky" coaching threshold: a bonus should celebrate a visibly clean
    // arc, never merely the absence of a warning.
    static constexpr float kSmoothnessRewardThreshold = 0.75f;
    // Analogous bilateral spatial-symmetry qualification threshold for
    // off-hand guard blocks once BilateralSpatialSymmetry's 10s evidence gate
    // is satisfied.
    static constexpr float kSpatialSymmetryRewardThreshold = 0.65f;

    // `0` keeps the original open-ended free-play behavior. A positive score
    // goal turns the existing target/combat loop into a finite practice drill
    // without inventing a parallel target system or changing score authority.
    explicit SimpleDojoMode(uint32_t completionScoreGoal = 0,
                            BasicTrainingPolicy training = {},
                            BasicResearchPolicy research = BasicResearchPolicy::Disabled)
        : m_training(training, research), m_completionScoreGoal(completionScoreGoal) {
        CombatArena::Config combatConfig;
        combatConfig.autoRespawn = true;
        combatConfig.useAttackToken = true;
        combatConfig.tokenCooldown = kMarksmanInterAttackCooldown;
        selectExerciseContactPolicy(combatConfig, m_training.policy().exercise,
                                    m_training.researchPolicy());
        m_arena.setConfig(combatConfig);
        m_arena.reserveDrones(BasicEncounterRecipe::kMaxDrones);

        // Spatial encounter publication is deferred until the first trustworthy
        // headset pose of this tracking-continuity segment. The concrete target
        // retains its historical authored value for direct/test inspection, but
        // practiceTarget() does not publish it until the encounter frame exists.
    }

    // ── GameSystem seam (substrate reads + movementSummary come from the
    //    base; only free-play policy is answered here) ─────────────────────
    const Target*       practiceTarget() const override {
        return (!m_encounterFrame.valid() || m_recoverySecondsRemaining > 0.0f ||
                m_rightControllerSafetyPaused)
            ? nullptr : &m_targets[0];
    }
    std::span<const Target> practiceTargets() const override {
        return practiceTarget() ? std::span<const Target>(m_targets) : std::span<const Target>{};
    }
    float               targetFlash01() const override { return hitFlash01(); }
    PracticeRoundModel  practiceRound() const override {
        return PracticeRoundModel{
            .available = true,
            .roundIndex = m_completedPracticeRounds + 1,
            .targetHits = m_practiceRoundHits,
            .targetHitGoal = kPracticeRoundTargetHits,
            .completedRounds = m_completedPracticeRounds,
            .completionFlash01 = m_practiceRoundCompleteFlash > 0.0f
                ? glm::clamp(m_practiceRoundCompleteFlash / kPracticeRoundFlashSeconds,
                             0.0f, 1.0f)
                : 0.0f,
        };
    }

    BasicPlayerModel basicPlayer() const override {
        return BasicPlayerModel{
            .available = true,
            .recovering = m_recoverySecondsRemaining > 0.0f,
            .interactionPaused = m_rightControllerSafetyPaused,
            .recoverySecondsRemaining = glm::max(0.0f, m_recoverySecondsRemaining),
            .defeats = m_defeatCount,
            .worldFromAuthored = m_encounterFrame.worldFromAuthored(),
        };
    }

    BasicDrillModel basicDrill() const override {
        BasicDrillModel m = m_drill.model(resolveBasicDrillPolicy(tuning()));
        m.spatialSymmetryQualified = m.spatialSymmetryQualified || drillSpatialSymmetryQualified();
        return m;
    }
    BasicTrainingModel basicTraining() const override { return m_training.model(); }
    BasicTrainingRequest requestBasicTraining(const BasicTrainingPolicy& policy) override {
        return m_training.request(policy);
    }

    HudModel hud() const override {
        // levelLabel stays empty (default-constructed) — free-play has no
        // level banner, so there is nothing mode-specific left to set here.
        return makeCombatHud(m_health, kMaxHealth, m_saber.energy(), kMaxEnergy,
                             m_score, m_flow.value(), m_flow.best(),
                             m_arena, playerHitFlash01(), m_movement.activePrompt(),
                             focusBonusPoints());
    }

    SessionSummary summary() const override {
        SessionSummary s = makeCombatSummary("basic", "free-play", m_score, m_arena,
                                             m_flow.best(), m_health, focusBonusPoints());
        // Preserve the existing persisted outcome meaning. Runtime defeat count
        // is intentionally presentation-only for this MVP; adding longitudinal
        // fall statistics later should use an explicit schema field rather than
        // silently redefining the generic terminal `defeated` boolean.
        s.defeated = m_health <= 0.0f;
        s.basicDrill = m_drill.summary(resolveBasicDrillPolicy(tuning()));
        s.basicTraining = m_training.summary();
        return s;
    }

    bool runComplete() const override {
        return m_completionScoreGoal > 0 && m_score >= m_completionScoreGoal;
    }

    // ── Concrete accessors kept for the contract tests + render bridge ───
    const Target& target() const { return m_targets[0]; }
    // Live reach analytics (read-only) — lets a contract test drive scripted
    // tracking and assert both the dwell grid and the warped spawn behavior.
    // Forwards to MovementCoverage, which owns the analytics (one grid, one
    // owner); this mode only consumes its hint.
    const ReachCoverage& reach() const { return m_movement.reach(); }
    float hitFlash01() const { return m_targets[0].hitFlash01 > 0.0f ? m_targets[0].hitFlash01 : 0.0f; }
    uint32_t score() const { return m_score; }
    const std::vector<Drone>& drones() const { return m_arena.drones(); }
    const std::array<Bolt, CombatArena::kMaxBolts>& bolts() const { return m_arena.bolts(); }
    uint32_t deflections() const { return m_arena.deflections(); }
    uint32_t hitsTaken() const { return m_arena.hitsTaken(); }
    uint32_t combo() const { return m_flow.value(); }
    uint32_t bestCombo() const { return m_flow.best(); }
    uint32_t completionScoreGoal() const { return m_completionScoreGoal; }
    std::span<const PresentationCue> presentationCues() const override {
        return std::span<const PresentationCue>(m_presentationCues).first(m_presentationCueCount);
    }
    float health() const { return m_health; }
    float energy() const { return m_saber.energy(); }
    bool recovering() const { return m_recoverySecondsRemaining > 0.0f; }
    float recoverySecondsRemaining() const {
        return glm::max(0.0f, m_recoverySecondsRemaining);
    }
    uint32_t defeats() const { return m_defeatCount; }
    float playerHitFlash01() const {
        return m_playerHitFlash > 0.0f ? m_playerHitFlash / kFlashSeconds : 0.0f;
    }

private:
    // Free-play rules; the substrate (saber/meter/analytics) has already
    // advanced when the base calls this — see GameSystem::update()'s frame
    // contract.
    void tick(double appTime, float dt, const TrackingFrame& tracking) override {
        // Zero/invalid rule intervals cannot publish a control transaction.
        if (!std::isfinite(appTime) || appTime < 0.0 || !std::isfinite(dt) || dt <= 0.0f) {
            m_presentationCueCount = 0;
            m_arena.expirePresentationCues();
            return;
        }
        m_training.beginStep(tracking.frameIndex, appTime);
        static_assert(kBasicTrainingMaxBlocks == kAttackExposureMaxBlocks);
        if (!m_arena.bindExposureBlock(m_training.model().blockIndex)) {
            m_arena.quiesceThreats(kPostTrackingResumeAttackDelay);
            return;
        }
        m_trainingActiveStep = false;
        advanceRules(appTime, dt, tracking);
        m_training.finishStep(m_trainingActiveStep ? dt : 0.0f);
    }

    void advanceRules(double appTime, float dt, const TrackingFrame& tracking) {
        // Cues describe only this completed rule step. The app turns them into
        // value audio requests before the next update can replace this span.
        m_presentationCueCount = 0;
        // Arena cues are frame-scoped even on rule steps that intentionally skip
        // CombatArena::update() during recovery/controller-loss safety.
        m_arena.expirePresentationCues();
        for (auto& target : m_targets) {
            target.hitFlash01 = glm::max(0.0f, target.hitFlash01 - dt / kPracticeTargetHitFlashSeconds);
        }
        if (m_playerHitFlash > 0.0f) m_playerHitFlash -= dt;
        if (m_practiceRoundCompleteFlash > 0.0f) {
            m_practiceRoundCompleteFlash -= dt;
        }
        m_drill.tick(dt);

        // Gameplay world coordinates become valid only after the first trusted
        // head pose of this continuity segment. Until then there is deliberately
        // no target or combat roster to interact with.
        if (!ensureEncounterFrame(tracking)) return;

        if (m_recoverySecondsRemaining > 0.0f) {
            if (tracking.rightControllerTracked == 0) {
                m_rightControllerSafetyPaused = true;
            }
            // Treat Android/OpenXR suspension or lost head tracking as a pause in
            // the recovery clock, just like other world-anchored Basic rules.
            // Movement analytics still ran in GameSystem::update(), but gameplay
            // remains quiescent until a trustworthy world anchor returns.
            if (worldInteractionTracked(tracking)) {
                m_recoverySecondsRemaining = glm::max(
                    0.0f, m_recoverySecondsRemaining - dt);
                if (m_recoverySecondsRemaining <= 0.0f) {
                    m_health = kMaxHealth;
                    m_saber.refillEnergy();
                    m_playerHitFlash = 0.0f;
                    m_arena.quiesceThreats(kPostRecoveryAttackDelay);
                    emitPresentationCue(CueId::BasicPlayerRecovered,
                                        posePosition(tracking.headsetPose));
                }
            }
            return;
        }

        // Losing the saber controller must never become a damage trap. Canonical
        // tracking already tells us the hand is unavailable, so Basic freezes
        // scored interactions and removes immediate attack pressure until the
        // right controller is tracked again. The arena's lifetime statistics and
        // deterministic RNG remain untouched.
        if (tracking.rightControllerTracked == 0) {
            if (!m_rightControllerSafetyPaused) {
                m_rightControllerSafetyPaused = true;
                m_arena.quiesceThreats(kPostTrackingResumeAttackDelay);
            }
            return;
        }
        if (m_rightControllerSafetyPaused) {
            m_rightControllerSafetyPaused = false;
            m_arena.quiesceThreats(kPostTrackingResumeAttackDelay);
        }

        // A request waits through recovery/dropout; controls precede combat.
        const glm::vec3 head = posePosition(tracking.headsetPose);
        const bool safe = worldInteractionTracked(tracking) && m_saber.valid() &&
            std::isfinite(head.x) && std::isfinite(head.y) && std::isfinite(head.z);
        if (safe && !runComplete() && m_training.canCommit()) {
            const auto recipe = makeBasicEncounterRecipe(
                m_training.pendingPolicy(), m_training.researchPolicy());
            if (recipe.count > 0 && recipe.count <= BasicEncounterRecipe::kMaxDrones &&
                m_arena.canBindExposureBlock(m_training.pendingBlockIndex())) {
                const float grace = glm::max(kBasicTrainingEntryGraceSeconds,
                                            m_arena.attackTokenDelaySeconds());
                // Max roster storage was reserved at construction and receipt
                // capacity is admitted. Publication below is bounded/no IO.
                m_training.commit();
                publishEncounterRecipe(recipe);
                m_saber.breakKinematicContinuity(); // no sweep across policy publication
                m_arena.quiesceThreats(grace);
            }
        }
        m_trainingActiveStep = safe;

        // A target is a scored world interaction, not a recorder probe. Hold
        // its respawn clock during a lost head anchor; updateTarget() retains
        // its own SaberController validity check for the saber hand.
        if (worldInteractionTracked(tracking)) {
            for (std::size_t i = 0; i < m_targets.size(); ++i) {
                // The arrival cue is useful only while this target can be
                // interacted with. Recovery and tracking loss return above or
                // skip this block, just as they pause the respawn clock.
                auto& arrival = m_targets[i].arrival01;
                arrival = glm::max(0.0f, arrival - dt / kPracticeTargetArrivalSeconds);
                updateTarget(dt, m_targets[i], m_spawnIndices[i]);
            }
        }

        CombatArena::Input in = buildCombatInput(m_saber, tracking, appTime, dt);
        const auto encounter = m_encounterFrame.worldFromAuthored();
        in.exposureRight = glm::vec3(encounter[0]);
        in.exposureForward = -glm::vec3(encounter[2]);
        in.exposureFrameValid = m_encounterFrame.valid();
        applyOffHandGuard(in, tracking);
        applyCombat(m_arena.update(in));
    }

    // Acquire the Basic encounter exactly once per tracking-continuity segment.
    // The first valid head pose defines a player-relative yaw/translation frame;
    // after that, ordinary head motion moves through the world instead of moving
    // the world with the player. A continuity break invalidates the frame below
    // and the next trustworthy sample reconstructs only transient spatial state.
    [[nodiscard]] bool ensureEncounterFrame(const TrackingFrame& tracking) {
        if (m_encounterFrame.valid()) return true;
        if (!m_encounterFrame.acquire(tracking)) return false;

        // CombatArena keeps cumulative statistics/RNG outside reset(), so a
        // source-space change can safely rebuild the roster without rewriting
        // score/evidence accumulated before the discontinuity.
        publishEncounterRecipe(makeBasicEncounterRecipe(m_training.policy(),
                                                        m_training.researchPolicy()));

        for (std::size_t i = 0; i < m_targets.size(); ++i) {
            auto& target = m_targets[i];
            if (!m_encounterAnchoredOnce || target.alive) {
                target.position = m_encounterFrame.toWorld(
                    BasicEncounterLayout::kTargetSpots[m_spawnIndices[i]]);
            }
            if (!m_encounterAnchoredOnce) {
                target.alive = true;
                target.respawnIn = 0.0f;
            }
        }
        m_arena.quiesceThreats(m_encounterAnchoredOnce
            ? kPostTrackingResumeAttackDelay : kInitialAttackDelay);
        m_encounterAnchoredOnce = true;
        return true;
    }

    void onKinematicContinuityBreak(KinematicContinuityBreak reason) override {
        if (reason == KinematicContinuityBreak::SampleGap) {
            // Missing derivatives do not establish a new tracking origin.
            // Retain the world anchor and roster, but never resume into stale
            // projectiles, attack reservations or cross-gap contact history.
            m_arena.quiesceThreats(kPostTrackingResumeAttackDelay);
            return;
        }
        // A new XR/replay source segment may use a different coordinate origin.
        // Never connect world-space gameplay geometry across that boundary.
        m_encounterFrame.reset();
        m_arena.reset();
    }

    static void selectExerciseContactPolicy(CombatArena::Config& config,
                                            BasicExercise exercise,
                                            BasicResearchPolicy research) noexcept {
        const bool exactResearch = basicExerciseAvailable(exercise, research) &&
            exercise != BasicExercise::Deflection;
        config.meleeAuthority = exactResearch ? MeleeCollisionAuthority::ExactSolidsResearch
                                              : MeleeCollisionAuthority::LegacySphere;
        config.modeledCutRule = exactResearch ? MeleeModeledCutRule::ResearchArcadeColorCommit
                                              : MeleeModeledCutRule::Disabled;
    }

    void publishEncounterRecipe(const BasicEncounterRecipe& recipe) {
        m_arena.reset(); // cancels old tickets before new block ownership
        CombatArena::Config config = m_arena.config();
        selectExerciseContactPolicy(config, m_training.policy().exercise,
                                    m_training.researchPolicy());
        m_arena.setConfig(config);
        // Capacity was pre-admitted before policy commit; reset closed all pressure.
        (void)m_arena.bindExposureBlock(m_training.model().blockIndex);
        for (std::size_t i = 0; i < recipe.count; ++i) {
            const auto& spawn = recipe.marksmen[i];
            // Frozen encounter azimuth, not live head yaw or incoming trajectory.
            // Eight half-open 45-degree bins begin at -180; +180 wraps to bin 0.
            const auto delta = spawn.authoredPosition - BasicEncounterLayout::kAuthoredHead;
            constexpr float pi = 3.14159265358979323846f;
            const auto bin = static_cast<unsigned>((std::atan2(delta.x, -delta.z) + pi) / (pi / 4.0f));
            m_arena.addDrone(recipe.buzzsaws[i] ? DroneVariant::Buzzsaw : DroneVariant::Marksman,
                m_encounterFrame.toWorld(spawn.authoredPosition), spawn.phase,
                recipe.hoverScale, static_cast<std::uint8_t>(bin % kAttackAuthoredLanes));
        }
    }

    // Turn the arena's per-frame combat outcome into score / combo / HP.
    // (Scoring is BasicGameSystem policy; the arena owns only the mechanics.)
    void applyCombat(const CombatArena::Events& ev) {
        m_training.observe({.deflections = static_cast<uint32_t>(ev.deflections),
            .offHandBlocks = static_cast<uint32_t>(ev.offHandBlocks),
            .returnedDroneHits = static_cast<uint32_t>(ev.deflectKills),
            .playerHits = static_cast<uint32_t>(ev.playerHits),
            .modeledCutKills = static_cast<uint32_t>(ev.modeledCutKills)});
        const uint32_t deflections = static_cast<uint32_t>(ev.deflections);
        const uint32_t offHandBlocks = static_cast<uint32_t>(ev.offHandBlocks);
        if (deflections > 0 || offHandBlocks > 0) {
            const BasicDrillObservation drill = m_drill.observeDefenseActions(
                resolveBasicDrillPolicy(tuning()), deflections, offHandBlocks,
                drillSpatialSymmetryQualified());
            if (drill.drillCompleted) {
                emitPresentationCue(CueId::BasicDrillComplete,
                                     latestDefenseCuePosition());
            }
        }
        if (ev.deflections > 0) m_flow.extend(static_cast<uint32_t>(ev.deflections));
        for (int k = 0; k < ev.deflectKills; ++k) {
            m_score += 2;
            m_flow.extend(2);
        }
        // A *game-defined* modeled shell crossing; never a measured physical cut.
        // Only the explicit research policy can emit this separate event.
        for (int k = 0; k < ev.modeledCutKills; ++k) {
            m_score += 3;
            m_flow.extend(2);
        }
        // A block is a clean defensive read, same flow credit as a deflection.
        // It normally has no score/kill because the bolt is absorbed; when the
        // carried focus is symmetry, the existing verified gesture earns one
        // small, bounded training bonus per block to invite off-hand use.
        if (ev.offHandBlocks > 0) {
            m_flow.extend(static_cast<uint32_t>(ev.offHandBlocks));
            const uint32_t bonus =
                symmetryFocusBlockBonus(ev.offHandBlocks, tuning().symmetryEmphasis);
            m_score += bonus;
            recordFocusBonus(bonus);
        }
        if (ev.playerHits > 0) {
            m_health = glm::max(
                0.0f, m_health - kBoltDamage * static_cast<float>(ev.playerHits));
            m_playerHitFlash = kFlashSeconds;
            m_flow.breakChain();

            if (m_health <= 0.0f && m_recoverySecondsRemaining <= 0.0f) {
                ++m_defeatCount;
                m_recoverySecondsRemaining = kPlayerRecoverySeconds;
                // Remove only active pressure. Combat statistics, roster identity,
                // deterministic RNG, and this frame's already-emitted PlayerHit
                // cue all survive the transition.
                m_arena.quiesceThreats(kPostRecoveryAttackDelay);
                emitPresentationCue(CueId::BasicPlayerDefeated,
                                    latestPlayerHitCuePosition());
            }
        }
    }

    // Rules-side half of adaptive placement: ReachCoverage *suggests* (a
    // direction into the least-trained cell), this mode *decides* (blend it
    // with the authored ring and clamp to the play box). Deterministic —
    // hint and spot both derive from tracking + dt, so a replay reproduces
    // the identical spawn sequence.
    // Authored warp strength, scaled up when the carried session focus is reach
    // (SessionTuning::reachEmphasis). Neutral tuning leaves it at kWarpStrength,
    // so free-play with no career carry-over behaves exactly as before.
    float effectiveWarpStrength() const {
        return kWarpStrength * (1.0f + kReachEmphasisGain * tuning().reachEmphasis);
    }

    float effectiveSymmetryWarpStrength() const {
        return kWarpStrength * (1.0f + kSymmetryEmphasisGain * tuning().symmetryEmphasis);
    }

    // Smoothness is measured by MovementCoverage before this mode's tick(),
    // so this rule only consumes recorder-derived evidence and never invents
    // its own motion metric. Fractional future emphasis remains fair: credit
    // carries between qualifying cuts, producing at most one bonus per cut
    // and exactly one extra point per clean cut at full emphasis.
    uint32_t smoothnessFocusHitBonus() {
        const FlowQuality& flow = m_movement.flow();
        if (tuning().smoothnessEmphasis <= 0.0f ||
            !flow.evidenceSufficient() ||
            flow.smoothness01() < kSmoothnessRewardThreshold) {
            return 0;
        }

        m_smoothnessBonusCredit += tuning().smoothnessEmphasis;
        const uint32_t bonus = static_cast<uint32_t>(m_smoothnessBonusCredit);
        m_smoothnessBonusCredit -= static_cast<float>(bonus);
        return bonus;
    }

    glm::vec3 warpedSpawnSpot(const glm::vec3& authored) const {
        const glm::vec3 authoredWorld = m_encounterFrame.toWorld(authored);
        const ReachFocusHint hint = reachFocusHint();
        // One shared trust gate (movement/ReachCoverage.h) turns the hint into a
        // bias magnitude; 0 => no adaptation this respawn (cold/disabled hint).
        // The strength itself carries the cross-session reach emphasis.
        const float reachBias = reachBiasFactor(hint, effectiveWarpStrength());

        // On the left practice lane (authored.x < 0), also consult bilateral
        // spatial-symmetry deficit so an un-mirrored right-hand quadrant pulls
        // the left-lane respawn toward its mirrored left-hand counterpart.
        const BilateralSpatialDeficit symDeficit = bilateralSpatialDeficit();
        const float symBias = (authored.x < 0.0f && symDeficit.valid && symDeficit.deficit01 > 0.0f)
            ? glm::clamp(symDeficit.deficit01 * effectiveSymmetryWarpStrength(), 0.0f, 0.85f)
            : 0.0f;

        if (reachBias <= 0.0f && symBias <= 0.0f) return authoredWorld;

        glm::vec3 mixed = authoredWorld;
        if (symBias > reachBias) {
            const glm::vec3 symPull = m_encounterFrame.toWorld(
                BasicEncounterLayout::kAuthoredHead + symDeficit.mirroredLeftDir * kWarpReachM);
            mixed = glm::mix(authoredWorld, symPull, symBias);
        } else {
            const glm::vec3 reachPull = hint.head + hint.direction * kWarpReachM;
            mixed = glm::mix(authoredWorld, reachPull, reachBias);
        }

        // Clamp in the authored player-relative encounter frame, not the raw
        // OpenXR LOCAL frame. The fair/reachable box therefore rotates and
        // translates with the player's continuity-segment anchor.
        glm::vec3 placed = m_encounterFrame.toAuthored(
            m_encounterFrame.clampTargetWorld(mixed));
        // Keep each practice lane lateral, including analytics-driven respawns.
        // The central forward sight line belongs to incoming combat threats.
        placed.x = authored.x > 0.0f
            ? glm::clamp(placed.x, BasicEncounterLayout::kTargetLaneInnerX,
                         BasicEncounterLayout::kTargetMax.x)
            : glm::clamp(placed.x, BasicEncounterLayout::kTargetMin.x,
                         -BasicEncounterLayout::kTargetLaneInnerX);
        return m_encounterFrame.toWorld(placed);
    }

    void updateTarget(float dt, Target& target, std::size_t& spawnIndex) {
        if (!target.alive) {
            target.respawnIn -= dt;
            if (target.respawnIn <= 0.0f) {
                spawnIndex = (spawnIndex + BasicEncounterLayout::kPracticeTargetCount) %
                               BasicEncounterLayout::kTargetSpots.size();
                target.position = warpedSpawnSpot(
                    BasicEncounterLayout::kTargetSpots[spawnIndex]);
                target.alive = true;
                target.arrival01 = 1.0f;
            }
            return;
        }

        if (m_saber.valid() &&
            m_saber.sweptPointDistance(target.position) <=
                target.radius + kBladeRadius) {
            target.alive     = false;
            target.respawnIn = kRespawnSeconds;
            target.hitFlash01  = 1.0f;
            target.arrival01 = 0.0f;
            emitPresentationCue(CueId::PracticeTargetHit, target.position);
            const BasicDrillObservation drill = m_drill.observeTargetAction(
                resolveBasicDrillPolicy(tuning()), drillSmoothnessQualified());
            if (drill.drillCompleted) {
                emitPresentationCue(CueId::BasicDrillComplete, target.position);
            }
            ++m_practiceRoundHits;
            m_training.observe({.targetHits = 1});
            if (m_practiceRoundHits >= kPracticeRoundTargetHits) {
                ++m_completedPracticeRounds;
                m_practiceRoundHits = 0;
                m_practiceRoundCompleteFlash = kPracticeRoundFlashSeconds;
                emitPresentationCue(CueId::PracticeRoundComplete, target.position);
            }
            const uint32_t focusBonus = smoothnessFocusHitBonus();
            const uint32_t scoreDelta = 1 + focusBonus;
            m_score += scoreDelta;
            recordFocusBonus(focusBonus);
            m_flow.extend(scoreDelta);
        }
    }

    glm::vec3 latestDefenseCuePosition() const {
        const std::span<const PresentationCue> cues = m_arena.cues();
        for (std::size_t i = cues.size(); i > 0; --i) {
            const PresentationCue& cue = cues[i - 1];
            if (cue.id == CueId::BoltDeflect || cue.id == CueId::OffHandBlock) {
                return cue.position;
            }
        }
        return m_saber.segment().tip;
    }

    [[nodiscard]] bool drillSmoothnessQualified() const noexcept {
        const FlowQuality& flow = m_movement.flow();
        return flow.evidenceSufficient() &&
               flow.smoothness01() >= kSmoothnessRewardThreshold;
    }

    [[nodiscard]] bool drillSpatialSymmetryQualified() const noexcept {
        const BilateralSpatialSymmetrySummary sym = m_movement.bilateralSpatial().summary();
        return sym.evidenceSufficient &&
               sym.symmetry01 >= kSpatialSymmetryRewardThreshold;
    }

    glm::vec3 latestPlayerHitCuePosition() const {
        const std::span<const PresentationCue> cues = m_arena.cues();
        for (std::size_t i = cues.size(); i > 0; --i) {
            const PresentationCue& cue = cues[i - 1];
            if (cue.id == CueId::PlayerHit) return cue.position;
        }
        return m_saber.segment().tip;
    }

    void emitPresentationCue(CueId id, const glm::vec3& position) {
        if (m_presentationCueCount < m_presentationCues.size()) {
            m_presentationCues[m_presentationCueCount++] = {id, position};
        }
    }

    // Shared members (m_saber/m_flow/m_movement) live in GameSystem; m_arena
    // lives in CombatGameSystem. Only free-play-specific state remains here.
    BasicEncounterFrame m_encounterFrame;
    BasicTrainingState m_training;
    bool            m_trainingActiveStep = false;
    bool            m_encounterAnchoredOnce = false;
    std::array<Target, BasicEncounterLayout::kPracticeTargetCount> m_targets{{
        Target{BasicEncounterLayout::kTargetSpots[0]},
        Target{BasicEncounterLayout::kTargetSpots[1]},
    }};
    std::array<std::size_t, BasicEncounterLayout::kPracticeTargetCount> m_spawnIndices{0, 1};
    std::array<PresentationCue, 8> m_presentationCues{};
    std::size_t     m_presentationCueCount = 0;
    uint32_t        m_score      = 0;
    uint32_t        m_completionScoreGoal = 0;
    uint32_t        m_practiceRoundHits = 0;
    uint32_t        m_completedPracticeRounds = 0;
    float           m_practiceRoundCompleteFlash = 0.0f;
    BasicDrillProgress m_drill;
    float           m_playerHitFlash = 0.0f;
    float           m_health     = kMaxHealth;
    float           m_recoverySecondsRemaining = 0.0f;
    uint32_t        m_defeatCount = 0;
    bool            m_rightControllerSafetyPaused = false;
    float           m_smoothnessBonusCredit = 0.0f;
};

// The retrofitted basic system is the second consumer of the universal combat
// components; expose it under the vision's name without breaking pinned callers.
using BasicGameSystem = SimpleDojoMode;

}  // namespace mdojo
