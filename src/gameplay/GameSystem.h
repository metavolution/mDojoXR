#pragma once
#include "gameplay/PlayerTurn.h"

#include "gameplay/combat/AttackExposure.h"

// GameSystem — the thin seam the app loop and render bridge talk to, so
// DojoApp::run() no longer knows which mode it is driving. Three implementations:
//   BasicGameSystem     (= SimpleDojoMode)   — free-play target + marksman drones
//   MeTaImmOrTaLSystem                        — campaign of combat levels
//   FlowGuideMode                             — non-combat movement-wellness flow
// All three expose the shared session read model: saber/movement state, an
// optional practice Target, a HudModel, and an end summary. Combat is an
// optional facet: only combat modes expose a CombatArena for presentation.
//
// gameplay-layer only. Concrete system construction lives in
// GameSystemFactory.h and consumes an already-resolved GameSystemSpec, keeping
// CLI/application policy outside this interface.

#include <algorithm>
#include <cstdint>
#include <span>

#include "gameplay/ComboMeter.h"
#include "gameplay/Saber.h"
#include "gameplay/SaberController.h"
#include "gameplay/Target.h"
#include "gameplay/PresentationCue.h"
#include "gameplay/BasicDrillProgress.h"
#include "gameplay/wellness/FlowProgressModel.h"
#include "gameplay/BasicTrainingState.h"
#include "gameplay/SessionTuning.h"
#include "movement/MovementCoverage.h"
#include "tracking/BodyPosture.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

class CombatArena;

// Presentation-facing snapshot of a system's session state. Pure data so the
// HUD builder stays headless and both systems can populate it uniformly.
struct HudModel {
    float    health     = 0.0f;
    float    maxHealth  = 100.0f;
    float    energy     = 0.0f;
    float    maxEnergy  = 100.0f;
    uint32_t score      = 0;
    uint32_t combo      = 0;
    uint32_t bestCombo  = 0;
    uint32_t deflections = 0;
    uint32_t hitsTaken   = 0;
    uint32_t offHandBlocks = 0;  // bolts stopped by a raised off-hand guard
    // Read-only attribution for score earned from a carried training focus.
    // It is presentation data, never a renderer-owned score accumulator.
    uint32_t focusBonusPoints = 0;
    float    playerHitFlash01 = 0.0f;
    // Optional top-of-screen banner, e.g. "LEVEL 1  MARKSMAN" or "SURVIVAL".
    // Empty for the basic free-play mode. Fixed capacity keeps HudModel a POD.
    char     levelLabel[32] = {};
    // Optional live coaching cue from MovementCoverage (movement/
    // MovementCoverage.h), e.g. "TRY: SWING OVERHEAD". Empty when no region
    // of the reach envelope has gone unused long enough to nudge.
    char     movementPrompt[32] = {};
};

// Optional shared practice-round projection. This is deliberately a read model,
// not a second score authority: Basic mode derives it from already-scored
// practice-target hits so hosts can present a compact repeatable drill without
// resetting lifetime score, combo, recording, or run termination. Other modes
// simply expose the inactive default.
struct PracticeRoundModel {
    bool     available = false;
    uint32_t roundIndex = 0;          // one-based current round when available
    uint32_t targetHits = 0;          // progress inside the current round
    uint32_t targetHitGoal = 0;       // fixed goal for the current round
    uint32_t completedRounds = 0;     // monotonic presentation/training progress
    float    completionFlash01 = 0.0f; // transient acknowledgement, 0..1
};

// Basic-only player-loop projection. The Basic rules own defeat/recovery; hosts
// only render this value. Recovery is intentionally not another score or
// termination authority: endless Basic returns to play after a short safe gap.
struct BasicPlayerModel {
    bool     available = false;
    bool     recovering = false;
    bool     interactionPaused = false;
    float    recoverySecondsRemaining = 0.0f;
    uint32_t defeats = 0;
    // Read-only Basic placement, shared by gameplay and Quest environment.
    // Identity until a trustworthy head pose establishes the encounter frame.
    glm::mat4 worldFromAuthored{1.0f};
};

// Basic training-cycle projection and completed-session interpretation live in
// BasicDrillProgress.h. GameSystem exposes only the value views; Basic remains
// the sole owner of the curriculum state machine.

// End-of-run gameplay outcome — the truth-capture counterpart to the movement
// report (tools/report_session.py). Persisted as JSON at exit so a session's
// gameplay result survives into report/review without re-simulating. `frames`
// and `durationSeconds` are filled by the app loop; the rest by the system.
struct SessionSummary {
    char     mode[16]        = {};   // "basic" | "immortal"
    char     stage[32]       = {};   // level label, or "free-play"
    uint32_t frames          = 0;
    double   durationSeconds = 0.0;
    uint32_t score           = 0;
    uint32_t deflections     = 0;
    uint32_t dronesDestroyed = 0;
    uint32_t modeledCutKills = 0; // fictional game-model outcome, distinct from physical observation
    uint32_t hitsTaken       = 0;
    uint32_t offHandBlocks   = 0;   // bolts stopped by a raised off-hand guard
    uint32_t bestCombo       = 0;
    // Extra score granted by the carried training focus. This is kept
    // separate from score so a review can distinguish ordinary combat output
    // from the bounded analytics->rules incentive.
    uint32_t focusBonusPoints = 0;
    float    hullRemaining   = 0.0f;
    bool     defeated        = false;  // hull reached zero
    // Progression depth (0 for endless free-play). stageSeconds is time spent in
    // the current/terminal stage — for a survival defeat, how long you lasted;
    // stagesCleared counts purist levels beaten this run (0..2).
    float    stageSeconds    = 0.0f;
    uint32_t stagesCleared   = 0;
    // Wellness-pillar progression (FlowGuideMode): deliberate stillness
    // holds honoured this run. Stays 0 in combat modes — additive, same
    // absent-tolerant reader contract as every summary growth before it.
    uint32_t holdsCompleted  = 0;

    // Basic-only curriculum interpretation. It remains nested under the
    // gameplay summary rather than becoming a second persistence authority.
    // Non-Basic modes leave the default `available=false` value untouched.
    BasicDrillSessionSummary basicDrill{};
    BasicTrainingSummary basicTraining{};
    // Cumulative authored-direction facts; no block-local readiness inference.
    AttackExposureSummary attackExposure{};
};

// World-anchored progress needs a trustworthy headset pose. Individual rules
// still validate their own tool: saber work uses SaberController::valid(),
// while the off-hand guard uses BodyPosture's left-hand check. This intentionally
// does not gate recorder capture, movement analytics, rendering, or
// controller-local saber state, whose ownership differs from world rules.
// Keeping the anchor rule beside the combat-input adapter prevents modes from
// growing subtly different interpretations of a tracking dropout.
inline bool worldInteractionTracked(const TrackingFrame& tracking) {
    return tracking.headsetTracked != 0;
}

// One physical off-hand-engagement gesture shared by combat and wellness:
// raise the tracked left controller into the same band MovementCoverage uses
// for its OffHandPassive coaching nudge. Both poses must be tracked: a missing
// controller or head simply reports "not engaged"; it never manufactures a
// relative posture from absent tracking.
inline bool offHandEngaged(const TrackingFrame& tracking) {
    return BodyPosture::offHandGuardRaised(tracking);
}

// Missing observation continuity (including a replay wrap) invalidates
// derivatives, but retains the chosen viewpoint. A source/acquisition change
// can establish a different coordinate origin.
enum class KinematicContinuityBreak {
    SampleGap,
    SourceSegment,
};

// The base owns only the substrate every active mode genuinely shares: saber,
// flow feedback, movement analytics, and session tuning. Combat has two real
// consumers and lives in CombatGameSystem; Wellness must not allocate it.
//
// EDUCATIONAL — the frame contract, in one paragraph: update() is a
// template method with a FIXED order — body first (the saber follows the
// grip pose), meters, then analytics, then the mode's own rules via tick().
// Analytics-before-rules is what keeps the one-way flow honest (a mode that
// reads m_movement during tick() always sees this frame's truth), and
// hoisting the preamble here means a future mode CANNOT forget to feed the
// analytics or the saber — it only writes tick(), and the substrate comes
// with the seam. Every substrate step is a deterministic function of its
// current state, dt, and tracking. That makes current-rule evaluation
// predictable; product replay remains motion review, not historical result
// reproduction.
class GameSystem {
public:
    virtual ~GameSystem() = default;
    const glm::mat4& worldFromTracking() const noexcept { return m_playerTurn.worldFromTracking; }

    // Advance one frame from recorder truth. appTime is source-elapsed seconds,
    // rulesDt is the bounded simulated step; observationDt is admitted source
    // time between continuous tracking samples. Keeping them separate prevents
    // a host/capture stall from being compressed into fake kinematic speed.
    // Non-virtual on purpose (see the frame contract above); modes implement
    // tick() below.
    void update(double appTime, float rulesDt, float observationDt,
                const TrackingFrame& tracking) {
        // No input integration across missing observation time. The bounded
        // rules clock may advance combat, but cannot reconstruct a held stick.
        if (m_playerTurn.observe(tracking, observationDt)) {
            m_saber.breakKinematicContinuity();
            // Old and new world-space poses use different coordinate maps.
            // Re-anchor mode-local derivatives before supplying the new pose,
            // without treating a chosen turn as a new tracking/source segment.
            onPlayerWorldChanged();
        }
        const TrackingFrame gameplayTracking = trackingInPlayerWorld(tracking, m_playerTurn.worldFromTracking);
        m_saber.update(rulesDt, observationDt, gameplayTracking); // body + admitted impact motion
        // A lost world anchor must not silently consume a reward streak. The
        // mode rules below apply the same gate to their own score/progression
        // clocks, while analytics remains deliberately live on raw truth.
        if (worldInteractionTracked(tracking)) m_flow.tick(rulesDt);
        m_movement.update(observationDt, tracking); // analytics: source-observation time
        tick(appTime, rulesDt, gameplayTracking);           // rules: bounded simulation time
    }

    // SessionRuntime calls this before a new source segment or observation gap.
    // The default preserves the existing explicit source-boundary API. Only
    // that boundary clears navigation; a temporal gap retains the viewpoint.
    // This is narrower than a gameplay reset: score, rules clocks and recorded
    // frames remain intact. Modes retain their existing authority to re-anchor
    // encounter placement and cancel threats at this safety boundary.
    void breakKinematicContinuity(
        KinematicContinuityBreak reason = KinematicContinuityBreak::SourceSegment) {
        if (reason == KinematicContinuityBreak::SourceSegment) m_playerTurn.reset();
        m_saber.breakKinematicContinuity();
        m_movement.breakKinematicContinuity();
        onKinematicContinuityBreak(reason);
    }

    // Optional presentation facet. Only combat modes expose it; an absent
    // pointer is a meaningful non-combat state, not an empty arena workaround.
    virtual const CombatArena* combatArena() const { return nullptr; }

    // Small mode-owned presentation events that are not CombatArena events.
    // The returned span is frame-scoped, like arena cues: consumers translate
    // it to sound/haptics immediately and never retain it as gameplay state.
    // This is deliberately a narrow read seam, not a general event bus.
    virtual std::span<const PresentationCue> presentationCues() const { return {}; }

    // Read model for presentation. The substrate halves are answered here once
    // — a mode only overrides what is genuinely its own policy.
    const SaberSegment& saber() const { return m_saber.segment(); }
    bool                saberValid() const { return m_saber.valid(); }
    void setSaberContactMode(SaberContactMode mode) noexcept { m_saber.setContactMode(mode); }
    // Canonical live coaching classification for read-only presentation.
    // MovementCoverage remains the owner of the derived decision.
    MovementPromptId    movementPrompt() const { return m_movement.activePrompt(); }
    // Body-relative cell identities need no player-world projection.
    ReachExplorationModel reachExploration() const {
        return m_movement.reach().explorationModel();
    }
    // Analytics retains its raw tracking-space hint. Rules and presentation
    // consume a value projected into the same player world as saber/head/hands.
    // Direction uses w=0 (rotation only); head uses w=1 (includes translation).
    // Sector/band/confidence remain analytics facts, never reclassified by yaw.
    ReachFocusHint reachFocusHint() const {
        ReachFocusHint hint = m_movement.reach().focusHint();
        if (hint.valid) {
            hint.head = glm::vec3(worldFromTracking() * glm::vec4(hint.head, 1.0f));
            hint.direction = glm::vec3(worldFromTracking() * glm::vec4(hint.direction, 0.0f));
        }
        return hint;
    }
    BilateralSpatialSymmetrySummary bilateralSpatialSymmetry() const noexcept {
        return m_movement.bilateralSpatial().summary();
    }
    BilateralSpatialDeficit bilateralSpatialDeficit() const noexcept {
        BilateralSpatialDeficit deficit = m_movement.bilateralSpatial().weakestLeftDeficit();
        if (deficit.valid) {
            deficit.mirroredLeftDir =
                glm::vec3(worldFromTracking() * glm::vec4(deficit.mirroredLeftDir, 0.0f));
        }
        return deficit;
    }
    // Free-play practice target, or nullptr for systems that have none.
    // Named to avoid colliding with SimpleDojoMode's concrete `target()`
    // (which returns a reference the contract tests dereference directly).
    virtual const Target*       practiceTarget() const = 0;
    virtual std::span<const Target> practiceTargets() const {
        const auto* target = practiceTarget();
        return target ? std::span<const Target>(target, 1) : std::span<const Target>{};
    }
    // Hit-flash animation for the practice target (0 when idle or absent).
    virtual float               targetFlash01() const { return 0.0f; }
    // Optional mode-owned cycle phase for a read-only target guidance effect.
    // It is normalized to [0,1) and carries no collision, scoring, or input
    // authority; the renderer decides how (or whether) to animate it.
    virtual float               targetGuidancePhase01() const { return 0.0f; }

    // Optional bounded practice cadence. This never controls score or
    // termination; it lets all presentation hosts observe the same derived
    // target-drill progress rather than inventing host-local round counters.
    virtual PracticeRoundModel  practiceRound() const { return {}; }

    // Optional Basic player-loop projection. The Basic mode uses this to expose
    // its short defeat/recovery state to presentation without teaching hosts
    // how health, threat quiescence, or restart cadence work.
    virtual BasicPlayerModel    basicPlayer() const { return {}; }

    // Optional Basic curriculum projection. Like PracticeRoundModel this is a
    // derived training/readability layer over authoritative interactions, not
    // an alternate score or termination authority.
    virtual BasicDrillModel     basicDrill() const { return {}; }
    virtual BasicTrainingModel basicTraining() const { return {}; }
    virtual FlowProgressModel flowProgress() const { return {}; }
    // Single-threaded domain request; Basic commits at an accepted safe step.
    virtual BasicTrainingRequest requestBasicTraining(const BasicTrainingPolicy&) {
        return BasicTrainingRequest::NotBasic;
    }

    // Overlay snapshot.
    virtual HudModel hud() const = 0;

    // End-of-run combat outcome (frames/duration filled in by the app loop).
    virtual SessionSummary summary() const = 0;

    // End-of-run movement-coaching outcome (frames/duration filled in by the
    // app loop, matching summary()'s convention) — the movement-pillar
    // counterpart, so coaching history survives a run the same way combat
    // truth does. Non-virtual: the base owns the analytics, so this answer
    // can never diverge between modes.
    MovementSummary movementSummary() const { return m_movement.summary(); }

    // True once the run has reached a terminal state (e.g. survival hull loss),
    // letting the app loop end the session cleanly. Endless modes return false.
    virtual bool runComplete() const { return false; }

    // Seed this run's cross-session adaptive bias (see SessionTuning). Called
    // once by makeGameSystem() right after construction; left neutral when there
    // is no carry-over, so the authored/default path is completely unchanged.
    void setSessionTuning(const SessionTuning& tuning) {
        // The composition root already normalizes resolved specs. Direct mode
        // callers still cross the same finite-value boundary; std::clamp alone
        // would retain NaN and poison downstream reach/pacing calculations.
        m_tuning = normalizedSessionTuning(tuning);
    }

    // Composition/persistence may record the effective values after the
    // ownership-boundary clamp. Rules still use the protected accessor below;
    // this read-only public view cannot turn reporting into a tuning authority.
    const SessionTuning& sessionTuning() const { return m_tuning; }

protected:
    // Navigation changes derived player-world coordinates while raw tracking
    // remains continuous. Modes may invalidate world-space pose deltas here;
    // source/gap lifecycle responses (encounter reset, threat cancellation)
    // belong exclusively to onKinematicContinuityBreak below.
    virtual void onPlayerWorldChanged() {}

    // Modes with their own pose-delta state can join the shared source-boundary
    // rule without exposing that state to the app or session host.
    virtual void onKinematicContinuityBreak() {}
    // Existing modes only need derivative invalidation. Modes with an origin
    // anchor may distinguish a missing interval from a new coordinate segment.
    virtual void onKinematicContinuityBreak(KinematicContinuityBreak) {
        onKinematicContinuityBreak();
    }

    // Read the carried adaptive bias — modes consult this when scaling their
    // own adaptive mechanic (e.g. SimpleDojoMode's reach-warp strength).
    const SessionTuning& tuning() const { return m_tuning; }

    // The mode's own per-frame rules, called after the substrate has
    // advanced (see update() above). Everything a mode needs is either a
    // parameter or a protected member below.
    virtual void tick(double appTime, float dt, const TrackingFrame& tracking) = 0;

    PlayerTurn m_playerTurn;
    SaberController  m_saber;     // blade + energy, derived from the grip pose
    ComboMeter       m_flow;      // flow/continuity feedback
    MovementCoverage m_movement;  // derived analytics over recorder truth
    SessionTuning    m_tuning;    // cross-session adaptive bias (neutral by default)
};

}  // namespace mdojo
