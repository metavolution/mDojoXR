#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "gameplay/wellness/FlowGuideMode.h"
#include "render/QuestHudComposition.h"

// Contract for the wellness-pillar FlowGuideMode:
//   - touching each station in turn advances the sequence deterministically
//     and completing all eight wraps back to Centre, counting one cycle;
//     (this first check ALSO pins the sub-verdict-gate behavior: only ~0.1 s
//     of sampled motion, so measured-flow pacing must never engage)
//   - the mode never fails: health/hullRemaining stay at max and `defeated`
//     is always false, even across a long run with no input at all;
//   - the shared CombatArena stays empty (no drones ever spawn) — this mode
//     only borrows the arena to satisfy the GameSystem seam;
//   - the HUD level label reflects the current station, so a render bridge
//     showing `levelLabel` gives the player a readable cue;
//   - measured-flow pacing: a jerky smoothness verdict inserts exactly one
//     kJerkySettleSeconds breath pause per touch, a smooth verdict never
//     throttles, and the whole mechanism is deterministic;
//   - stillness holds (the meditation leg): every completed cycle gates the
//     next behind one kHoldSeconds hold at Centre — fidgeting restarts it,
//     tracking loss only pauses it, and station touches stay blocked until
//     the hold is honoured.

namespace {

using mdojo::FlowGuideMode;
using mdojo::FlowStation;
using mdojo::TrackingFrame;

constexpr float kDt = 1.0f / 60.0f;

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

const glm::vec3 kHead(0.0f, 1.7f, 0.0f);

// A frame whose right controller sits exactly on the current station's
// target — segmentPointDistance is then 0 regardless of grip orientation, so
// this always counts as a touch when the saber is tracked.
TrackingFrame frameTouchingStation(FlowStation station, bool trackRight = true) {
    TrackingFrame f;
    f.headsetTracked = 1;
    f.headsetPose.position[0] = kHead.x;
    f.headsetPose.position[1] = kHead.y;
    f.headsetPose.position[2] = kHead.z;

    const glm::vec3 target = kHead + FlowGuideMode::stationOffset(station);
    f.rightControllerTracked = trackRight ? 1 : 0;
    f.rightControllerPose.position[0] = target.x;
    f.rightControllerPose.position[1] = target.y;
    // The blade starts kEmitterOffsetFromGrip in front of the grip (-Z for an
    // identity pose), so back the grip off until the blade passes through the
    // station marker instead of placing the bare grip on it.
    f.rightControllerPose.position[2] =
        target.z + mdojo::SaberController::kEmitterOffsetFromGrip + 0.10f;
    f.rightControllerPose.orientation[3] = 1.0f;  // identity
    return f;
}

bool enterHold(FlowGuideMode& game);

bool checkSequenceAdvancesAndCompletesOneCycle() {
    FlowGuideMode game;

    for (std::size_t i = 0; i < FlowGuideMode::kSequence.size(); ++i) {
        const FlowStation expected = FlowGuideMode::kSequence[i];
        if (game.currentStation() != expected) {
            return fail("station index drifted from the authored sequence");
        }
        const TrackingFrame f = frameTouchingStation(expected);
        game.update(0.0, kDt, kDt, f);
        if (game.touches() != i + 1) {
            return fail("a station touch did not register exactly once");
        }
    }

    if (game.currentStation() != FlowStation::Centre) {
        return fail("sequence did not wrap back to Centre after the last station");
    }
    if (game.cyclesCompleted() != 1) {
        return fail("completing all eight stations did not count as one cycle");
    }
    if (game.summary().stagesCleared != 1) {
        return fail("SessionSummary.stagesCleared did not report the completed cycle");
    }
    return true;
}

bool checkNeverEntersAFailureStateAndArenaStaysEmpty() {
    FlowGuideMode game;
    // Untracked saber for a long run: never a valid touch, never any input.
    const TrackingFrame idle = frameTouchingStation(FlowStation::Centre, /*trackRight=*/false);

    for (int i = 0; i < 60 * 30; ++i) {  // 30 s
        game.update(0.0, kDt, kDt, idle);
    }

    if (game.touches() != 0) return fail("an untracked saber somehow registered a touch");
    if (game.combatArena() != nullptr) {
        return fail("FlowGuideMode exposed a combat arena despite owning no combat state");
    }
    if (game.hud().health != FlowGuideMode::kMaxHealth) {
        return fail("HUD health dropped despite no combat ever occurring");
    }

    const mdojo::SessionSummary s = game.summary();
    if (s.defeated) return fail("wellness mode reported a failure state");
    if (s.hullRemaining != FlowGuideMode::kMaxHealth) {
        return fail("hullRemaining drifted from max with no damage source");
    }
    if (std::strcmp(s.mode, "wellness") != 0) return fail("SessionSummary.mode was not \"wellness\"");
    return true;
}

bool checkHudLevelLabelReflectsCurrentStation() {
    FlowGuideMode game;
    const TrackingFrame f = frameTouchingStation(FlowStation::Centre, /*trackRight=*/false);
    game.update(0.0, kDt, kDt, f);  // one frame, saber untracked, station unchanged

    const mdojo::HudModel hud = game.hud();
    if (std::strstr(hud.levelLabel, FlowGuideMode::stationLabel(FlowStation::Centre)) == nullptr) {
        return fail("HUD level label did not mention the current station");
    }
    return true;
}

bool checkBreathGuidancePhaseAdvancesOnlyWithWorldTracking() {
    if (std::strcmp(FlowGuideMode::breathInstruction(0.0f), "INHALE") != 0 ||
        std::strcmp(FlowGuideMode::breathInstruction(0.499f), "INHALE") != 0 ||
        std::strcmp(FlowGuideMode::breathInstruction(0.5f), "EXHALE") != 0 ||
        std::strcmp(FlowGuideMode::breathInstruction(1.0f), "EXHALE") != 0) {
        return fail("breath instruction did not map the normalized pulse phase deterministically");
    }
    FlowGuideMode game;
    const TrackingFrame tracked = frameTouchingStation(FlowStation::Centre, /*trackRight=*/false);
    game.update(0.0, kDt, kDt, tracked);
    const float advanced = game.targetGuidancePhase01();
    if (advanced <= 0.0f || advanced >= 1.0f) {
        return fail("tracked wellness step did not advance a normalized breath phase");
    }

    TrackingFrame lost = tracked;
    lost.headsetTracked = 0;
    game.update(kDt, kDt, kDt, lost);
    if (game.targetGuidancePhase01() != advanced) {
        return fail("head-tracking loss advanced the world-anchored breath guidance phase");
    }
    return true;
}

// Wellness owns its progress cue; SessionReadView only borrows it for the
// completed step. This pins both meaningful milestones and the frame-scoped
// lifetime that keeps a completed chime from repeating on later frames.
bool checkWellnessMilestonesEmitFrameScopedSpatialCues() {
    FlowGuideMode game;
    game.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Centre));

    const std::span<const mdojo::PresentationCue> stationCues = game.presentationCues();
    const glm::vec3 centre = kHead + FlowGuideMode::stationOffset(FlowStation::Centre);
    if (stationCues.size() != 1 ||
        stationCues.front().id != mdojo::CueId::WellnessStationReached ||
        glm::any(glm::notEqual(stationCues.front().position, centre))) {
        return fail("a station touch did not emit one spatial wellness cue");
    }

    // The cue expires with the next completed rule step, even if that step
    // cannot touch the new station.
    game.update(kDt, kDt, kDt, frameTouchingStation(FlowStation::Low));
    if (!game.presentationCues().empty()) {
        return fail("a wellness station cue leaked into a later rule step");
    }

    FlowGuideMode holdGame;
    if (!enterHold(holdGame)) return fail("could not set up a wellness hold cue");
    int frames = 0;
    while (holdGame.holding() && frames < 60 * 5) {
        holdGame.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Centre));
        ++frames;
    }
    const std::span<const mdojo::PresentationCue> holdCues = holdGame.presentationCues();
    if (holdGame.holding() || holdCues.size() != 1 ||
        holdCues.front().id != mdojo::CueId::WellnessHoldComplete ||
        glm::any(glm::notEqual(holdCues.front().position, centre))) {
        return fail("a completed stillness hold did not emit one spatial wellness cue");
    }
    return true;
}

// Carry-over reach focus tightens only extremity stations. A deliberately
// near-edge pose must therefore pass the authored neutral radius but be held
// back by the focused overhead radius; Centre remains intentionally gentle.
bool checkReachFocusTightensOnlyExtremityStations() {
    constexpr float kNearEdgeOffset = 0.17f;

    FlowGuideMode neutral;
    FlowGuideMode focused;
    focused.setSessionTuning(mdojo::SessionTuning{.reachEmphasis = 1.0f});

    TrackingFrame centre = frameTouchingStation(FlowStation::Centre);
    centre.rightControllerPose.position[0] += kNearEdgeOffset;
    neutral.update(0.0, kDt, kDt, centre);
    focused.update(0.0, kDt, kDt, centre);
    if (neutral.touches() != 1 || focused.touches() != 1) {
        return fail("reach focus tightened the Centre rest station");
    }

    TrackingFrame overhead = frameTouchingStation(FlowStation::Overhead);
    overhead.rightControllerPose.position[0] += kNearEdgeOffset;
    neutral.update(kDt, kDt, kDt, overhead);
    focused.update(kDt, kDt, kDt, overhead);
    if (neutral.touches() != 2) {
        return fail("near-edge overhead pose should pass the neutral station radius");
    }
    if (focused.touches() != 1 || focused.currentStation() != FlowStation::Overhead) {
        return fail("reach focus did not tighten the overhead station radius");
    }
    return true;
}

// A smoothness carry-over opens the existing breath-pause mechanic before
// FlowQuality has enough samples for a reactive verdict. This pins that it is
// proactive, bounded, and does not alter the station sequence itself.
bool checkSmoothnessFocusOpensProactiveBreathPacing() {
    FlowGuideMode neutral;
    FlowGuideMode focused;
    focused.setSessionTuning(mdojo::SessionTuning{.smoothnessEmphasis = 1.0f});

    if (neutral.breathCycleSeconds() != FlowGuideMode::kBreathCycleSeconds ||
        focused.breathCycleSeconds() <= neutral.breathCycleSeconds()) {
        return fail("smoothness focus did not lengthen the visible breath cadence");
    }

    neutral.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Centre));
    focused.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Centre));
    if (neutral.touches() != 1 || neutral.settling()) {
        return fail("neutral early-session flow unexpectedly started a breath pause");
    }
    if (focused.touches() != 1 || !focused.settling() ||
        focused.currentStation() != FlowStation::Overhead) {
        return fail("smoothness focus did not open a proactive breath pause");
    }
    const std::span<const mdojo::PresentationCue> cues = focused.presentationCues();
    if (cues.size() != 2 || cues[0].id != mdojo::CueId::WellnessStationReached ||
        cues[1].id != mdojo::CueId::WellnessBreathInhale) {
        return fail("paced station touch did not emit station and inhale guidance cues");
    }
    if (focused.targetGuidancePhase01() >= neutral.targetGuidancePhase01()) {
        return fail("smoothness focus did not slow the target guidance phase");
    }

    for (int i = 0; i < 30; ++i) {
        focused.update((i + 1) * kDt, kDt, kDt, frameTouchingStation(FlowStation::Overhead));
    }
    if (focused.touches() != 1) {
        return fail("smoothness-focused breath pause released before its bounded duration");
    }
    return true;
}

bool checkSymmetryFocusGatesOnlyExtremityStations() {
    FlowGuideMode neutral;
    FlowGuideMode focused;
    focused.setSessionTuning(mdojo::SessionTuning{.symmetryEmphasis = 1.0f});

    // Centre stays a rest point in both paths; an absent left controller must
    // not make a symmetry session impossible before the first reach.
    neutral.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Centre));
    focused.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Centre));
    if (neutral.touches() != 1 || focused.touches() != 1) {
        return fail("symmetry focus incorrectly gated the Centre station");
    }

    // Neutral flow keeps its authored one-hand behavior. A symmetry-focused
    // run waits at the same overhead station and exposes an actionable cue.
    const TrackingFrame overhead = frameTouchingStation(FlowStation::Overhead);
    neutral.update(kDt, kDt, kDt, overhead);
    focused.update(kDt, kDt, kDt, overhead);
    if (neutral.touches() != 2) return fail("neutral overhead station was unexpectedly gated");
    if (focused.touches() != 1 ||
        std::strstr(focused.hud().levelLabel, "RAISE OFFHAND") == nullptr) {
        return fail("symmetry focus did not wait and cue for off-hand support");
    }

    TrackingFrame supported = overhead;
    supported.leftControllerTracked = 1;
    supported.leftControllerPose.position[0] = 0.0f;
    supported.leftControllerPose.position[1] = kHead.y - 0.25f;
    supported.leftControllerPose.position[2] = 0.0f;
    supported.leftControllerPose.orientation[3] = 1.0f;
    focused.update(2.0f * kDt, kDt, kDt, supported);
    if (focused.touches() != 2) {
        return fail("tracked, raised off-hand did not release the symmetry station");
    }
    return true;
}

// --- Measured-flow pacing (Slice J) ----------------------------------------
// Priming arc: swings the hand high above every station (grip at y = 2.30;
// the -Z blade stays >= 0.40 m from the nearest station centre, past the
// 0.19 m touch reach), so it drives the substrate's FlowQuality to a chosen
// verdict without ever advancing the sequence. Same two motion archetypes as
// flow_quality_contract: a pure 2 rad/s arc reads smooth (~1.0), the same
// arc plus 2 cm of 15 Hz tremor reads jerky (< 0.25).
TrackingFrame framePrimingArc(float t, bool tremor) {
    TrackingFrame f;
    f.headsetTracked = 1;
    f.headsetPose.position[0] = kHead.x;
    f.headsetPose.position[1] = kHead.y;
    f.headsetPose.position[2] = kHead.z;

    float x = 0.45f * std::sin(2.0f * t);
    if (tremor) x += 0.02f * std::sin(94.2f * t);
    f.rightControllerTracked = 1;
    f.rightControllerPose.position[0] = x;
    f.rightControllerPose.position[1] = 2.30f;
    f.rightControllerPose.position[2] = 0.10f;
    f.rightControllerPose.orientation[3] = 1.0f;  // identity: blade along -Z
    return f;
}

// Prime a mode's measured flow past the verdict gate; must never touch.
bool prime(FlowGuideMode& game, bool tremor, float seconds) {
    const int frames = static_cast<int>(seconds * 60.0f);
    for (int i = 0; i < frames; ++i) {
        game.update(0.0, kDt, kDt, framePrimingArc(static_cast<float>(i) * kDt, tremor));
    }
    return game.touches() == 0;
}

bool checkJerkyFlowInsertsABreathPauseBetweenStations() {
    FlowGuideMode game;
    if (!prime(game, /*tremor=*/true, 12.0f)) {
        return fail("the priming arc accidentally touched a station");
    }

    // First touch registers normally...
    game.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Centre));
    if (game.touches() != 1) return fail("first touch did not register under a jerky verdict");
    if (!game.settling()) return fail("a jerky verdict did not start a breath pause");
    if (std::strstr(game.hud().levelLabel, "INHALE") == nullptr &&
        std::strstr(game.hud().levelLabel, "EXHALE") == nullptr) {
        return fail("HUD level label did not expose the active breath direction");
    }

    // ...but riding the next station for 1 s (< kJerkySettleSeconds) must not
    // advance: the pause is the pacing.
    for (int i = 0; i < 60; ++i) {
        game.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Overhead));
    }
    if (game.touches() != 1) return fail("a touch registered inside the breath pause");

    // Keep riding: the touch must land right when the pause elapses.
    int extra = 0;
    while (game.touches() < 2 && extra < 60 * 4) {
        game.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Overhead));
        ++extra;
    }
    if (game.touches() != 2) return fail("the breath pause never released the next touch");
    const int paused = 60 + extra;  // frames between touch 1 and touch 2
    const int expected = static_cast<int>(FlowGuideMode::kJerkySettleSeconds * 60.0f);
    if (paused < expected - 3 || paused > expected + 3) {
        std::fprintf(stderr, "FAIL: breath pause lasted %d frames, expected ~%d\n",
                     paused, expected);
        return false;
    }
    return true;
}

bool checkSmoothFlowIsNeverThrottledEvenPastTheGate() {
    FlowGuideMode game;
    if (!prime(game, /*tremor=*/false, 15.0f)) {
        return fail("the priming arc accidentally touched a station");
    }

    // Exactly the pinned pre-slice walk: eight stations in eight consecutive
    // frames. Any settle pause would block at least one of them.
    for (std::size_t i = 0; i < FlowGuideMode::kSequence.size(); ++i) {
        const FlowStation expected = FlowGuideMode::kSequence[i];
        if (game.currentStation() != expected) {
            return fail("station index drifted from the authored sequence (smooth run)");
        }
        game.update(0.0, kDt, kDt, frameTouchingStation(expected));
        if (game.touches() != i + 1) {
            return fail("a smooth mover was throttled — pacing engaged above the threshold");
        }
    }
    if (game.cyclesCompleted() != 1) {
        return fail("smooth run did not complete the cycle at the pinned rate");
    }
    if (game.settling()) return fail("a smooth verdict started a breath pause");
    return true;
}

bool checkMeasuredFlowPacingIsDeterministic() {
    FlowGuideMode a, b;
    auto drive = [](FlowGuideMode& g) {
        for (int i = 0; i < 60 * 12; ++i) {
            g.update(0.0, kDt, kDt, framePrimingArc(static_cast<float>(i) * kDt, true));
        }
        for (int i = 0; i < 60 * 10; ++i) {  // ride whatever station is current
            g.update(0.0, kDt, kDt, frameTouchingStation(g.currentStation()));
        }
    };
    drive(a);
    drive(b);
    if (a.touches() != b.touches() || a.currentStation() != b.currentStation() ||
        a.cyclesCompleted() != b.cyclesCompleted() || a.settling() != b.settling()) {
        return fail("two identical streams diverged — pacing is not deterministic");
    }
    if (a.touches() < 2) {
        return fail("determinism fixture never exercised the pause/release path");
    }
    return true;
}

// --- Stillness holds (meditation leg) ---------------------------------------
// Walk one full cycle (sub-verdict-gate, so no breath pauses interfere) and
// leave the mode inside its post-cycle hold.
bool enterHold(FlowGuideMode& game) {
    for (std::size_t i = 0; i < FlowGuideMode::kSequence.size(); ++i) {
        game.update(0.0, kDt, kDt, frameTouchingStation(FlowGuideMode::kSequence[i]));
    }
    return game.touches() == FlowGuideMode::kSequence.size() &&
           game.cyclesCompleted() == 1 && game.holding();
}

bool checkStillnessHoldGatesTheNextCycle() {
    FlowGuideMode game;
    if (!enterHold(game)) return fail("completing a cycle did not enter the stillness hold");
    if (std::strstr(game.hud().levelLabel, "HOLD") == nullptr) {
        return fail("HUD level label did not cue the stillness hold");
    }

    // Riding another station during the hold neither touches nor accrues.
    for (int i = 0; i < 60; ++i) {
        game.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Overhead));
    }
    if (game.touches() != 8) return fail("a station touch registered during the hold");
    if (game.holdProgressSeconds() != 0.0f) {
        return fail("holding on the WRONG station accrued stillness progress");
    }

    // Resting quietly on Centre completes the hold in ~kHoldSeconds (one
    // extra frame anchors the speed sample; the arrival step from Overhead
    // is fidget-speed, not a teleport, so it must not count as rest either).
    int frames = 0;
    while (game.holding() && frames < 60 * 5) {
        game.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Centre));
        ++frames;
    }
    if (game.holding()) return fail("a quiet hold at Centre never completed");
    if (game.holdsCompleted() != 1) return fail("a completed hold was not counted");
    const int expected = static_cast<int>(FlowGuideMode::kHoldSeconds * 60.0f);
    if (frames < expected || frames > expected + 4) {
        std::fprintf(stderr, "FAIL: hold completed after %d frames, expected ~%d\n",
                     frames, expected);
        return false;
    }

    // The sequence resumes: the next Centre touch starts cycle two.
    game.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Centre));
    if (game.touches() != 9) return fail("the sequence did not resume after the hold");
    return true;
}

bool checkFidgetingRestartsTheHoldButKeepsTheSession() {
    FlowGuideMode game;
    if (!enterHold(game)) return fail("completing a cycle did not enter the stillness hold");

    // Accrue most of the hold...
    for (int i = 0; i < 150; ++i) {  // 2.5 s of quiet rest (first frame anchors)
        game.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Centre));
    }
    if (game.holdProgressSeconds() < 2.0f) {
        return fail("quiet rest at Centre did not accrue hold progress");
    }

    // ...then one fidget: 1 cm in one frame (0.6 m/s, over kStillSpeedMps but
    // still inside the station radius) restarts the hold from zero.
    TrackingFrame fidget = frameTouchingStation(FlowStation::Centre);
    fidget.rightControllerPose.position[0] += 0.01f;
    game.update(0.0, kDt, kDt, fidget);
    if (game.holdProgressSeconds() != 0.0f) {
        return fail("a fidget above the stillness speed did not restart the hold");
    }
    if (!game.holding()) return fail("a fidget ended the hold instead of restarting it");

    // The full hold is required again — no credit survives the fidget.
    int frames = 0;
    while (game.holding() && frames < 60 * 5) {
        game.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Centre));
        ++frames;
    }
    const int expected = static_cast<int>(FlowGuideMode::kHoldSeconds * 60.0f);
    if (frames < expected - 1 || frames > expected + 4) {
        std::fprintf(stderr, "FAIL: post-fidget hold took %d frames, expected ~%d\n",
                     frames, expected);
        return false;
    }
    return true;
}

bool checkTrackingLossPausesTheHoldWithoutResettingIt() {
    FlowGuideMode game;
    if (!enterHold(game)) return fail("completing a cycle did not enter the stillness hold");

    for (int i = 0; i < 91; ++i) {  // ~1.5 s of quiet rest (first frame anchors)
        game.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Centre));
    }
    const float accrued = game.holdProgressSeconds();
    if (accrued < 1.4f) return fail("quiet rest did not accrue expected progress");

    // A 1 s dropout: pause, don't penalise — progress is kept.
    for (int i = 0; i < 60; ++i) {
        game.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Centre, /*trackRight=*/false));
    }
    if (!game.holding()) return fail("a dropout ended the hold");
    if (game.holdProgressSeconds() != accrued) {
        return fail("a tracking dropout changed accrued hold progress");
    }

    // Resuming quietly finishes with only the REMAINING time (+1 re-anchor
    // frame) — the re-acquire step is a teleport-sized glitch, never a fidget.
    int frames = 0;
    while (game.holding() && frames < 60 * 5) {
        game.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Centre));
        ++frames;
    }
    const int remaining =
        static_cast<int>((FlowGuideMode::kHoldSeconds - accrued) * 60.0f);
    if (frames < remaining || frames > remaining + 4) {
        std::fprintf(stderr, "FAIL: resumed hold took %d frames, expected ~%d\n",
                     frames, remaining);
        return false;
    }
    if (game.holdsCompleted() != 1) return fail("the paused-and-resumed hold was not counted");
    return true;
}

// Head loss is distinct from the right-controller dropout above: the saber is
// still tracked, but its world anchor is not. The station marker must remain
// at its last valid location and hold progress must pause rather than treating
// the recorder's fallback pose as a new target origin.
bool checkHeadTrackingLossPreservesMarkerAndHold() {
    FlowGuideMode game;
    if (!enterHold(game)) return fail("completing a cycle did not enter the stillness hold");

    for (int i = 0; i < 91; ++i) {
        game.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Centre));
    }
    const float accrued = game.holdProgressSeconds();
    const glm::vec3 marker = game.practiceTarget()->position;
    if (accrued < 1.4f) return fail("quiet rest did not accrue expected progress");

    TrackingFrame lost = frameTouchingStation(FlowStation::Centre);
    lost.headsetTracked = 0;
    lost.headsetPose = {};  // the marker must not jump to this fallback pose
    for (int i = 0; i < 60; ++i) game.update(0.0, kDt, kDt, lost);

    if (!game.holding() || game.holdProgressSeconds() != accrued) {
        return fail("head tracking loss changed stillness-hold state");
    }
    if (glm::any(glm::notEqual(game.practiceTarget()->position, marker))) {
        return fail("head tracking loss moved the station marker to a fallback pose");
    }
    return true;
}

TrackingFrame supportedHoldFrame(FlowStation station = FlowStation::Centre) {
    TrackingFrame frame = frameTouchingStation(station);
    frame.leftControllerTracked = 1;
    frame.leftControllerPose.position[0] = -0.20f;
    frame.leftControllerPose.position[1] = kHead.y - 0.25f;
    frame.leftControllerPose.orientation[3] = 1.0f;
    return frame;
}

bool enterSymmetryHold(FlowGuideMode& game,
                       float emphasis = FlowGuideMode::kSymmetrySupportThreshold) {
    game.setSessionTuning(mdojo::SessionTuning{.symmetryEmphasis = emphasis});
    for (const FlowStation station : FlowGuideMode::kSequence) {
        game.update(0.0, kDt, kDt, supportedHoldFrame(station));
    }
    return game.holding() && game.touches() == FlowGuideMode::kSequence.size();
}

bool checkBilateralHoldRequiresQuietInBothHandsAndCompletesOnce() {
    FlowGuideMode game(1);
    if (!enterSymmetryHold(game)) return fail("focused cycle did not enter a hold");
    for (int i = 0; i < 61; ++i) game.update(0.0, kDt, kDt, supportedHoldFrame());
    if (game.holdProgressSeconds() < 0.9f ||
        std::strstr(game.hud().levelLabel, "HOLD BOTH") == nullptr) {
        return fail("bilateral stillness did not accrue with an explicit shared HUD cue");
    }
    const auto hud = mdojo::composeQuestHud(mdojo::makeSessionReadView(game),
                                           supportedHoldFrame(), false);
    if (hud.lineCount > mdojo::QuestHudComposition::kMaxLines || hud.lineCount == 0 ||
        std::strstr(hud.lines[0].text.data(), "HOLD BOTH") == nullptr) {
        return fail("completed read view did not carry bilateral guidance into the Quest HUD");
    }

    auto fidget = supportedHoldFrame();
    fidget.leftControllerPose.position[0] += 0.01f;
    game.update(0.0, kDt, kDt, fidget);
    if (game.holdProgressSeconds() != 0.0f || !game.holding() || game.runComplete()) {
        return fail("off-hand fidget failed to restart the incomplete bilateral hold");
    }
    int frames = 0;
    while (game.holding() && frames++ < 240) {
        game.update(0.0, kDt, kDt, supportedHoldFrame());
    }
    if (game.holdsCompleted() != 1 || !game.runComplete() || game.summary().holdsCompleted != 1 ||
        game.touches() != FlowGuideMode::kSequence.size() || game.summary().defeated) {
        return fail("bilateral completion altered station counts or failed its existing cycle goal");
    }
    const auto cues = game.presentationCues();
    if (cues.size() != 1 || cues[0].id != mdojo::CueId::WellnessHoldComplete) {
        return fail("bilateral completion did not use the existing single hold milestone");
    }
    game.update(0.0, kDt, kDt, supportedHoldFrame(FlowStation::Low));
    if (game.holdsCompleted() != 1) return fail("hold completion was counted twice");
    return true;
}

bool checkBilateralHoldDropoutsAndContinuityPauseWithoutCredit() {
    FlowGuideMode game;
    if (!enterSymmetryHold(game)) return fail("focused cycle did not enter a hold");
    for (int i = 0; i < 61; ++i) game.update(0.0, kDt, kDt, supportedHoldFrame());
    const float accrued = game.holdProgressSeconds();

    auto lost = supportedHoldFrame();
    lost.leftControllerTracked = 0;
    lost.leftControllerPose = {};
    for (int i = 0; i < 240; ++i) game.update(0.0, kDt, kDt, lost);
    if (!game.holding() || game.holdProgressSeconds() != accrued ||
        std::strstr(game.hud().levelLabel, "LEFT LOST") == nullptr) {
        return fail("left tracking loss changed progress or hid the hold pause");
    }
    game.update(0.0, kDt, kDt, supportedHoldFrame());
    if (game.holdProgressSeconds() != accrued) {
        return fail("first left reacquisition pose manufactured stillness time");
    }
    game.update(0.0, kDt, kDt, supportedHoldFrame());
    if (game.holdProgressSeconds() <= accrued) return fail("quiet reacquisition did not resume");

    for (const auto reason : {mdojo::KinematicContinuityBreak::SampleGap,
                              mdojo::KinematicContinuityBreak::SourceSegment}) {
        const float before = game.holdProgressSeconds();
        game.breakKinematicContinuity(reason);
        game.update(0.0, kDt, kDt, supportedHoldFrame());
        if (game.holdProgressSeconds() != before) {
            return fail("source/time boundary manufactured bilateral hold credit");
        }
    }
    for (bool headLost : {false, true}) {
        auto frame = supportedHoldFrame();
        if (headLost) frame.headsetTracked = 0;
        else frame.rightControllerTracked = 0;
        const float before = game.holdProgressSeconds();
        for (int i = 0; i < 20; ++i) game.update(0.0, kDt, kDt, frame);
        if (game.holdProgressSeconds() != before) return fail("head/right dropout changed bilateral progress");
        game.update(0.0, kDt, kDt, supportedHoldFrame());
        if (game.holdProgressSeconds() != before) return fail("head/right reacquisition earned anchor credit");
    }
    return true;
}

bool checkBilateralHoldDistinguishesPostureFromTrackingJumps() {
    FlowGuideMode game;
    if (!enterSymmetryHold(game)) return fail("focused cycle did not enter a hold");
    for (int i = 0; i < 61; ++i) game.update(0.0, kDt, kDt, supportedHoldFrame());
    const float before = game.holdProgressSeconds();
    auto jump = supportedHoldFrame();
    jump.leftControllerPose.position[0] += 1.0f;
    game.update(0.0, kDt, kDt, jump);
    if (game.holdProgressSeconds() != before) return fail("left teleport was judged as observed fidgeting");
    game.update(0.0, kDt, kDt, jump);
    if (game.holdProgressSeconds() <= before) return fail("quiet post-teleport sample did not resume");

    // Keep the post-jump X: this is a real, bounded lowering step,
    // rather than another teleport that should only re-anchor.
    auto lowered = jump;
    lowered.leftControllerPose.position[1] =
        kHead.y - mdojo::BodyPosture::kOffHandGuardRaiseBandM - 0.05f;
    game.update(0.0, kDt, kDt, lowered);
    if (game.holdProgressSeconds() != 0.0f ||
        std::strstr(game.hud().levelLabel, "RAISE OFFHAND") == nullptr) {
        return fail("observed lowered off-hand neither restarted nor explained the hold");
    }
    for (int i = 0; i < 240; ++i) game.update(0.0, kDt, kDt, lowered);
    if (!game.holding() || game.holdsCompleted() != 0 || game.holdProgressSeconds() != 0.0f) {
        return fail("a quiet but lowered off-hand completed the symmetry exercise");
    }
    return true;
}

bool checkSubthresholdSymmetryKeepsOneHandHold() {
    FlowGuideMode game;
    game.setSessionTuning(mdojo::SessionTuning{.symmetryEmphasis = 0.49f});
    if (!enterHold(game)) return fail("subthreshold focus changed station eligibility");
    if (std::strstr(game.hud().levelLabel, "HOLD STILL") == nullptr) {
        return fail("subthreshold focus enabled the bilateral hold instruction");
    }
    for (int i = 0; i < 200 && game.holding(); ++i) {
        game.update(0.0, kDt, kDt, frameTouchingStation(FlowStation::Centre));
    }
    if (game.holdsCompleted() != 1) return fail("subthreshold hold required a left controller");
    return true;
}

// Independently rotate/translate the input skeleton, including controller
// orientations. The exercise should follow the body, not the room's -Z axis.
TrackingFrame placedFlowFrame(FlowStation station, float yaw, glm::vec3 translation) {
    TrackingFrame frame = supportedHoldFrame(station);
    const glm::quat rotation = glm::angleAxis(yaw, glm::vec3(0.0f, 1.0f, 0.0f));
    auto place = [&](mdojo::TrackingPose& pose) {
        const glm::vec3 p = rotation * mdojo::posePosition(pose) + translation;
        const glm::quat q = rotation * mdojo::poseRotation(pose);
        for (int i = 0; i < 3; ++i) pose.position[i] = p[i];
        pose.orientation[0] = q.x;
        pose.orientation[1] = q.y;
        pose.orientation[2] = q.z;
        pose.orientation[3] = q.w;
    };
    place(frame.headsetPose);
    place(frame.leftControllerPose);
    place(frame.rightControllerPose);
    return frame;
}

bool checkLevelBodyPositionIsSharedWithGuard() {
    for (const float yaw : {-2.4f, -0.7f, 0.0f, 0.7f, 2.4f}) {
        const auto frame = placedFlowFrame(FlowStation::Centre, yaw, {1.5f, -0.2f, 2.0f});
        const glm::vec3 local(-0.3f, 0.4f, -0.6f);
        const glm::vec3 expected = mdojo::posePosition(frame.headsetPose) +
            mdojo::poseRotation(frame.headsetPose) * local;
        const auto position = mdojo::BodyPosture::headRelativePosition(frame.headsetPose, local);
        mdojo::TrackingPose point;
        for (int i = 0; i < 3; ++i) point.position[i] = position[i];
        if (glm::length(position - expected) > 1.0e-5f ||
            glm::length(mdojo::BodyPosture::headRelativeOffset(frame.headsetPose, point) - local) > 1.0e-5f) {
            return fail("level body position was not the inverse of the coverage offset");
        }
        const glm::vec3 expectedGuard = mdojo::posePosition(frame.headsetPose) +
            mdojo::poseRotation(frame.headsetPose) * mdojo::BodyPosture::kOffHandGuardStationLocal;
        if (glm::length(mdojo::BodyPosture::offHandGuardStationPosition(frame.headsetPose) - expectedGuard) > 1.0e-5f) {
            return fail("shared inverse changed the existing off-hand guard placement");
        }
    }
    return true;
}

bool checkFacingRelativeStationsAndBilateralCompletion() {
    const float pi = std::acos(-1.0f);
    for (const float yaw : {pi * 0.5f, -pi * 0.5f, pi}) {
        FlowGuideMode game(1);
        game.setSessionTuning(mdojo::SessionTuning{.reachEmphasis = 1.0f,
            .symmetryEmphasis = FlowGuideMode::kSymmetrySupportThreshold});
        const glm::vec3 translation(2.0f, 0.2f, -1.0f);
        for (std::size_t i = 0; i < FlowGuideMode::kSequence.size(); ++i) {
            const FlowStation station = FlowGuideMode::kSequence[i];
            const TrackingFrame frame = placedFlowFrame(station, yaw, translation);
            game.update(0.0, kDt, kDt, frame);
            mdojo::TrackingPose marker;
            for (int axis = 0; axis < 3; ++axis) {
                marker.position[axis] = game.practiceTarget()->position[axis];
            }
            const glm::vec3 local = mdojo::BodyPosture::headRelativeOffset(frame.headsetPose, marker);
            if (glm::length(local - FlowGuideMode::stationOffset(station)) > 1.0e-5f) {
                return fail("Flow marker did not retain its body-local offset after a turn");
            }
            if (game.touches() != i + 1 || game.presentationCues().size() != 1 ||
                game.presentationCues()[0].id != mdojo::CueId::WellnessStationReached ||
                glm::length(game.presentationCues()[0].position - game.practiceTarget()->position) > 1.0e-5f) {
                return fail("turned/translated focused reach changed touch or cue semantics");
            }
        }
        for (int i = 0; i < 200 && game.holding(); ++i) {
            game.update(0.0, kDt, kDt, placedFlowFrame(FlowStation::Centre, yaw, translation));
        }
        if (!game.runComplete() || game.cyclesCompleted() != 1 || game.holdsCompleted() != 1 ||
            game.presentationCues().size() != 1 ||
            game.presentationCues()[0].id != mdojo::CueId::WellnessHoldComplete) {
            return fail("a facing-relative bilateral exercise did not finish with its existing milestone");
        }
    }
    return true;
}

bool checkFacingRelativeMarkerIgnoresTiltAndSurvivesHeadLoss() {
    FlowGuideMode game;
    const float yaw = 0.7f;
    const glm::vec3 translation(-1.0f, 0.3f, 2.0f);
    auto frame = placedFlowFrame(FlowStation::Centre, yaw, translation);
    frame.rightControllerTracked = 0;
    const glm::quat yawRotation = mdojo::poseRotation(frame.headsetPose);
    const glm::vec3 expected = yawRotation *
        (kHead + FlowGuideMode::stationOffset(FlowStation::Centre)) + translation;
    for (const float pitch : {-0.9f, 0.0f, 0.9f}) {
        const glm::quat q = yawRotation *
            glm::angleAxis(pitch, glm::vec3(1.0f, 0.0f, 0.0f)) *
            glm::angleAxis(0.6f, glm::vec3(0.0f, 0.0f, 1.0f));
        frame.headsetPose.orientation[0] = q.x;
        frame.headsetPose.orientation[1] = q.y;
        frame.headsetPose.orientation[2] = q.z;
        frame.headsetPose.orientation[3] = q.w;
        game.update(0.0, kDt, kDt, frame);
        if (glm::length(game.practiceTarget()->position - expected) > 1.0e-5f) {
            return fail("looking up/down or rolling tilted the level Flow station");
        }
    }
    frame.headsetTracked = 0;
    frame.headsetPose = {};
    game.update(0.0, kDt, kDt, frame);
    if (glm::length(game.practiceTarget()->position - expected) > 1.0e-5f || game.touches() != 0) {
        return fail("turned-head loss moved the marker or invented a touch");
    }
    return true;
}

bool checkFacingRelativeStationsComposeWithNavigationOnce() {
    FlowGuideMode game;
    const float yaw = -0.6f;
    const glm::vec3 translation(1.3f, 0.1f, -0.7f);
    auto turn = placedFlowFrame(FlowStation::Centre, yaw, translation);
    turn.sourceKind = static_cast<std::uint8_t>(mdojo::TrackingSourceKind::LiveXR);
    turn.rightController.thumbstickX = 1.0f;
    turn.rightControllerPose.position[0] += 3.0f; // keep the warmup away from stations
    for (int i = 0; i < 30; ++i) game.update(0.0, kDt, kDt, turn);
    if (game.touches() != 0 || std::fabs(game.worldFromTracking()[0][2]) < 0.1f) {
        return fail("navigation fixture did not establish a turned, untouched Flow exercise");
    }
    const glm::quat physicalYaw = glm::angleAxis(yaw, glm::vec3(0.0f, 1.0f, 0.0f));
    for (std::size_t i = 0; i < FlowGuideMode::kSequence.size(); ++i) {
        const auto station = FlowGuideMode::kSequence[i];
        auto frame = placedFlowFrame(station, yaw, translation);
        frame.sourceKind = turn.sourceKind;
        const auto input = frame;
        game.update(0.0, kDt, kDt, frame);
        const glm::vec3 rawMarker = physicalYaw * (kHead + FlowGuideMode::stationOffset(station)) + translation;
        const glm::vec3 expected = glm::vec3(game.worldFromTracking() * glm::vec4(rawMarker, 1.0f));
        if (glm::length(game.practiceTarget()->position - expected) > 1.0e-5f || game.touches() != i + 1) {
            return fail("Flow station composed physical facing and navigation incorrectly");
        }
        if (std::memcmp(&input, &frame, sizeof(frame)) != 0) {
            return fail("Flow exercise mutated its canonical input");
        }
    }
    return true;
}

bool checkNavigationPausesHoldsWithoutChangingRawMovement() {
    for (const bool bilateral : {false, true}) {
        for (const float direction : {-1.0f, 1.0f}) {
            FlowGuideMode game(1), reference(1);
            const bool entered = bilateral
                ? enterSymmetryHold(game) && enterSymmetryHold(reference)
                : enterHold(game) && enterHold(reference);
            if (!entered) return fail("navigation fixture did not enter its hold");
            auto quiet = placedFlowFrame(FlowStation::Centre, 0.6f, {1.3f, 0.1f, -0.7f});
            if (!bilateral) quiet.leftControllerTracked = 0;
            for (int i = 0; i < 61; ++i) {
                game.update(0.0, kDt, kDt, quiet);
                reference.update(0.0, kDt, kDt, quiet);
            }
            const float accrued = game.holdProgressSeconds();
            if (accrued < 0.9f) return fail("navigation fixture did not earn initial hold credit");
            auto turn = quiet;
            turn.rightController.thumbstickX = direction;
            const auto original = turn;
            for (int i = 0; i < 48; ++i) {
                const auto previousMapping = game.worldFromTracking();
                game.update(0.0, kDt, kDt, turn);
                reference.update(0.0, kDt, kDt, quiet);
                if (game.worldFromTracking() == previousMapping ||
                    game.holdProgressSeconds() != accrued || !game.holding() ||
                    game.touches() != FlowGuideMode::kSequence.size() ||
                    game.cyclesCompleted() != 1 || game.holdsCompleted() != 0 ||
                    game.runComplete() || !game.presentationCues().empty()) {
                    return fail("navigation changed earned hold credit, exercise counts or completion");
                }
                if (std::memcmp(&original, &turn, sizeof(turn)) != 0) {
                    return fail("navigation mutated canonical hold input");
                }
                const auto actual = game.movementSummary();
                const auto expected = reference.movementSummary();
                if (actual.rightHandTravelM != expected.rightHandTravelM ||
                    actual.leftHandTravelM != expected.leftHandTravelM ||
                    actual.rightHandTrackedSeconds != expected.rightHandTrackedSeconds ||
                    actual.leftHandTrackedSeconds != expected.leftHandTrackedSeconds ||
                    actual.stillnessSeconds != expected.stillnessSeconds ||
                    actual.peakHandSpeedMps != expected.peakHandSpeedMps) {
                    return fail("derived navigation changed raw movement or observation evidence");
                }
            }
            const auto chosenMapping = game.worldFromTracking();
            game.update(0.0, kDt, kDt, quiet);
            if (game.worldFromTracking() != chosenMapping ||
                std::fabs(game.holdProgressSeconds() - (accrued + kDt)) > 1.0e-5f) {
                return fail("first comparable quiet interval failed to resume the remaining hold");
            }
            // Observed physical motion after a turn still breaks the hold.
            // Focused sessions exercise the left hand; neutral sessions the right.
            auto fidget = quiet;
            auto& hand = bilateral ? fidget.leftControllerPose : fidget.rightControllerPose;
            hand.position[0] += 0.01f;
            game.update(0.0, kDt, kDt, fidget);
            if (game.holdProgressSeconds() != 0.0f || !game.holding()) {
                return fail("a real post-turn hand fidget did not restart the hold");
            }
            for (int i = 0; i < 240 && game.holding(); ++i) {
                game.update(0.0, kDt, kDt, quiet);
            }
            if (!game.runComplete() || game.holdsCompleted() != 1 ||
                game.touches() != FlowGuideMode::kSequence.size() ||
                game.presentationCues().size() != 1 ||
                game.presentationCues()[0].id != mdojo::CueId::WellnessHoldComplete) {
                return fail("resumed hold lost its single authoritative completion milestone");
            }
        }
    }
    return true;
}

bool checkTurnedHoldDistinguishesGapsSourcesAndHeadLoss() {
    for (const bool bilateral : {false, true}) {
        FlowGuideMode game;
        if (!(bilateral ? enterSymmetryHold(game) : enterHold(game))) {
            return fail("continuity fixture did not enter its hold");
        }
        auto quiet = placedFlowFrame(FlowStation::Centre, -0.5f, {-0.8f, 0.2f, 1.7f});
        if (!bilateral) quiet.leftControllerTracked = 0;
        for (int i = 0; i < 61; ++i) game.update(0.0, kDt, kDt, quiet);
        auto turn = quiet;
        turn.rightController.thumbstickX = -1.0f;
        for (int i = 0; i < 24; ++i) game.update(0.0, kDt, kDt, turn);
        const auto chosenMapping = game.worldFromTracking();
        float accrued = game.holdProgressSeconds();
        if (chosenMapping == glm::mat4(1.0f) || accrued < 0.9f) {
            return fail("continuity fixture lacks a turned viewpoint and earned hold credit");
        }

        // SessionRuntime announces a missing interval before its bounded rules
        // update. Missing observation time cannot integrate the still-held stick.
        game.breakKinematicContinuity(mdojo::KinematicContinuityBreak::SampleGap);
        game.update(0.0, kDt, 0.0f, turn);
        if (game.worldFromTracking() != chosenMapping || game.holdProgressSeconds() != accrued) {
            return fail("sample gap integrated navigation, erased the viewpoint or manufactured hold time");
        }
        game.update(0.0, kDt, kDt, quiet);
        if (game.holdProgressSeconds() <= accrued) return fail("quiet post-gap interval failed to resume");
        accrued = game.holdProgressSeconds();

        auto lost = quiet;
        lost.headsetTracked = 0;
        lost.headsetPose = {};
        const auto marker = game.practiceTarget()->position;
        for (int i = 0; i < 10; ++i) game.update(0.0, kDt, kDt, lost);
        if (game.worldFromTracking() != chosenMapping || game.holdProgressSeconds() != accrued ||
            glm::length(game.practiceTarget()->position - marker) > 1.0e-5f) {
            return fail("turned-head dropout changed viewpoint, marker or earned credit");
        }
        game.update(0.0, kDt, kDt, quiet);
        if (game.holdProgressSeconds() != accrued) return fail("head reacquisition awarded anchor credit");
        game.update(0.0, kDt, kDt, quiet);
        if (game.holdProgressSeconds() <= accrued) return fail("quiet post-dropout interval failed to resume");
        accrued = game.holdProgressSeconds();

        game.breakKinematicContinuity(mdojo::KinematicContinuityBreak::SourceSegment);
        game.update(0.0, kDt, 0.0f, quiet);
        if (game.worldFromTracking() != glm::mat4(1.0f) || game.holdProgressSeconds() != accrued ||
            !game.holding() || game.holdsCompleted() != 0) {
            return fail("source boundary failed to reset mapping while preserving the unfinished exercise");
        }
        game.update(0.0, kDt, kDt, quiet);
        if (game.holdProgressSeconds() <= accrued) return fail("quiet new-source interval failed to resume");
    }
    return true;
}

// Observe the real substrate dispatcher without inheriting Flow's private
// anchor policy or constructing a combat encounter. This checks event routing,
// not the native/session source detector or actual Basic/Immortal lifecycle.
class NavigationNotificationProbe final : public mdojo::GameSystem {
public:
    unsigned remaps = 0, remapsAtTick = 0, sampleGaps = 0, sourceSegments = 0;
    const mdojo::Target* practiceTarget() const override { return nullptr; }
    mdojo::HudModel hud() const override { return {}; }
    mdojo::SessionSummary summary() const override { return {}; }
private:
    void onPlayerWorldChanged() override { ++remaps; }
    void onKinematicContinuityBreak(mdojo::KinematicContinuityBreak reason) override {
        if (reason == mdojo::KinematicContinuityBreak::SampleGap) ++sampleGaps;
        else ++sourceSegments;
    }
    void tick(double, float, const TrackingFrame&) override { remapsAtTick = remaps; }
};

bool checkNavigationNotificationsStaySeparateFromSourceLifecycle() {
    NavigationNotificationProbe game;
    auto frame = placedFlowFrame(FlowStation::Centre, 0.4f, {1.0f, 0.0f, 2.0f});
    frame.rightController.thumbstickX = 1.0f;
    game.update(0.0, kDt, kDt, frame);
    const auto mapping = game.worldFromTracking();
    if (game.remaps != 1 || game.remapsAtTick != 1 || game.sampleGaps != 0 ||
        game.sourceSegments != 0 || mapping == glm::mat4(1.0f)) {
        return fail("turn notification was late, absent or routed through source/gap lifecycle");
    }
    game.update(0.0, kDt, 0.0f, frame);
    if (game.remaps != 1 || game.worldFromTracking() != mapping) {
        return fail("missing observation time generated a navigation remap notification");
    }
    game.breakKinematicContinuity(mdojo::KinematicContinuityBreak::SampleGap);
    if (game.sampleGaps != 1 || game.sourceSegments != 0 || game.remaps != 1 ||
        game.worldFromTracking() != mapping) return fail("sample-gap notification changed source or navigation identity");
    game.breakKinematicContinuity(mdojo::KinematicContinuityBreak::SourceSegment);
    return game.sourceSegments == 1 && game.sampleGaps == 1 && game.remaps == 1 &&
                   game.worldFromTracking() == glm::mat4(1.0f)
               ? true
               : fail("source notification failed its separate mapping-reset contract");
}

bool checkHoldCoachInstruction(const FlowGuideMode& game, const TrackingFrame& frame,
                               FlowGuideMode::HoldGuidance expected, const char* text) {
    const auto hud = game.hud();
    if (game.holdGuidance() != expected ||
        std::memchr(hud.levelLabel, '\0', sizeof(hud.levelLabel)) == nullptr ||
        std::strstr(hud.levelLabel, text) == nullptr) {
        std::fprintf(stderr, "FAIL: expected hold guidance '%s', got '%.*s'\n", text,
                     static_cast<int>(sizeof(hud.levelLabel)), hud.levelLabel);
        return false;
    }
    const auto view = mdojo::makeSessionReadView(game);
    if (!view.flowProgress.available || view.flowProgress.holdGuidance != expected ||
        view.flowProgress.holding != game.holding()) {
        return fail("completed shared progress disagreed with the authoritative hold guidance");
    }
    const auto quest = mdojo::composeQuestHud(view, frame, false);
    const auto warning = mdojo::composeQuestHud(view, frame, true);
    if (quest.lineCount == 0 || quest.lineCount > mdojo::QuestHudComposition::kMaxLines ||
        std::strstr(quest.lines[0].text.data(), text) == nullptr ||
        warning.lineCount != mdojo::QuestHudComposition::kMaxLines ||
        std::strstr(warning.lines[0].text.data(), text) == nullptr ||
        warning.lines[warning.lineCount - 1].tone != mdojo::QuestHudTone::RecordingWarning) {
        return fail("shared hold coaching did not reach Quest or displaced its recording warning");
    }
    return true;
}

bool checkHoldCoachGuidesSaberMotionAndReturn() {
    using Guidance = FlowGuideMode::HoldGuidance;
    FlowGuideMode game(1);
    if (!enterHold(game)) return fail("coach fixture did not enter a hold");
    const auto quiet = frameTouchingStation(FlowStation::Centre);
    if (!checkHoldCoachInstruction(game, quiet, Guidance::Acquiring, "HOLD STILL - SETTLE")) return false;
    game.update(0.0, kDt, kDt, quiet);
    if (!checkHoldCoachInstruction(game, quiet, Guidance::Acquiring, "SETTLE")) return false;
    game.update(0.0, kDt, kDt, quiet);
    if (!checkHoldCoachInstruction(game, quiet, Guidance::Holding, "HOLD STILL") ||
        game.holdProgressSeconds() <= 0.0f) return fail("quiet coached interval earned no hold time");

    auto fidget = quiet;
    fidget.rightControllerPose.position[0] += 0.01f;
    const auto original = fidget;
    game.update(0.0, kDt, kDt, fidget);
    if (!checkHoldCoachInstruction(game, fidget, Guidance::SteadySaber, "STEADY SABER") ||
        game.holdProgressSeconds() != 0.0f || std::memcmp(&original, &fidget, sizeof(fidget)) != 0) {
        return fail("saber coaching changed reset policy or canonical input");
    }
    auto away = quiet;
    away.rightControllerPose.position[0] += 0.30f;
    for (int i = 0; i < 2; ++i) {
        game.update(0.0, kDt, kDt, away);
        if (!checkHoldCoachInstruction(game, away, Guidance::ReturnToCentre, "RETURN TO CENTRE") ||
            game.holdProgressSeconds() != 0.0f) return false;
    }
    game.update(0.0, kDt, kDt, quiet); // observed arrival is still movement
    if (!checkHoldCoachInstruction(game, quiet, Guidance::SteadySaber, "STEADY SABER")) return false;
    game.update(0.0, kDt, kDt, quiet);
    if (!checkHoldCoachInstruction(game, quiet, Guidance::Holding, "HOLD STILL")) return false;
    for (int i = 0; i < 240 && game.holding(); ++i) game.update(0.0, kDt, kDt, quiet);
    if (game.holdGuidance() != Guidance::None || !game.runComplete() ||
        game.holdsCompleted() != 1 || game.touches() != FlowGuideMode::kSequence.size() ||
        game.presentationCues().size() != 1 ||
        game.presentationCues()[0].id != mdojo::CueId::WellnessHoldComplete ||
        std::strstr(game.hud().levelLabel, "FLOW COMPLETE") == nullptr) {
        return fail("coach leaked after completion or changed the existing milestone");
    }
    return true;
}

bool checkHoldCoachDistinguishesOffHandAndBothHands() {
    using Guidance = FlowGuideMode::HoldGuidance;
    FlowGuideMode game;
    if (!enterSymmetryHold(game)) return fail("bilateral coach fixture did not enter a hold");
    const auto quiet = supportedHoldFrame();
    for (int i = 0; i < 2; ++i) game.update(0.0, kDt, kDt, quiet);
    auto left = quiet;
    left.leftControllerPose.position[0] += 0.01f;
    game.update(0.0, kDt, kDt, left);
    if (!checkHoldCoachInstruction(game, left, Guidance::SteadyOffHand, "STEADY OFFHAND") ||
        game.holdProgressSeconds() != 0.0f) return false;
    game.update(0.0, kDt, kDt, left);
    if (!checkHoldCoachInstruction(game, left, Guidance::Holding, "HOLD BOTH")) return false;
    auto both = left;
    both.leftControllerPose.position[0] += 0.01f;
    both.rightControllerPose.position[0] += 0.01f;
    game.update(0.0, kDt, kDt, both);
    if (!checkHoldCoachInstruction(game, both, Guidance::SteadyBoth, "STEADY BOTH HANDS")) return false;
    auto lowered = both;
    lowered.leftControllerPose.position[1] =
        kHead.y - mdojo::BodyPosture::kOffHandGuardRaiseBandM - 0.05f;
    for (int i = 0; i < 2; ++i) {
        game.update(0.0, kDt, kDt, lowered);
        if (!checkHoldCoachInstruction(game, lowered, Guidance::RaiseOffHand, "RAISE OFFHAND") ||
            game.holdProgressSeconds() != 0.0f) return false;
    }
    return game.holding() && game.holdsCompleted() == 0 &&
                   game.touches() == FlowGuideMode::kSequence.size()
               ? true : fail("descriptive bilateral coaching changed exercise counters");
}

bool checkHoldCoachExplainsPausesAndRecovers() {
    using Guidance = FlowGuideMode::HoldGuidance;
    FlowGuideMode game;
    if (!enterSymmetryHold(game)) return fail("pause coach fixture did not enter a hold");
    const auto quiet = placedFlowFrame(FlowStation::Centre, 0.4f, {1.0f, 0.0f, -2.0f});
    for (int i = 0; i < 61; ++i) game.update(0.0, kDt, kDt, quiet);
    float accrued = game.holdProgressSeconds();
    if (accrued < 0.9f) return fail("pause coach fixture lacks earned hold credit");
    auto turn = quiet;
    turn.rightController.thumbstickX = 1.0f;
    for (int i = 0; i < 10; ++i) {
        game.update(0.0, kDt, kDt, turn);
        if (!checkHoldCoachInstruction(game, turn, Guidance::Turning, "TURNING - HOLD PAUSED") ||
            game.holdProgressSeconds() != accrued) return false;
    }
    game.update(0.0, kDt, kDt, quiet);
    if (!checkHoldCoachInstruction(game, quiet, Guidance::Holding, "HOLD BOTH") ||
        game.holdProgressSeconds() <= accrued) return fail("navigation pause instruction remained latched");
    accrued = game.holdProgressSeconds();

    // Missing head first, then saber, then off-hand: availability outranks a
    // corrective movement instruction. None of these states invents motion.
    auto lost = quiet;
    lost.headsetTracked = lost.rightControllerTracked = lost.leftControllerTracked = 0;
    game.update(0.0, kDt, kDt, lost);
    if (!checkHoldCoachInstruction(game, lost, Guidance::HeadLost, "HEAD LOST - HOLD PAUSED")) return false;
    lost.headsetTracked = 1;
    game.update(0.0, kDt, kDt, lost);
    if (!checkHoldCoachInstruction(game, lost, Guidance::SaberLost, "SABER LOST - HOLD PAUSED")) return false;
    lost.rightControllerTracked = 1;
    game.update(0.0, kDt, kDt, lost);
    if (!checkHoldCoachInstruction(game, lost, Guidance::OffHandLost, "LEFT LOST - HOLD PAUSED") ||
        game.holdProgressSeconds() != accrued) return fail("tracking-loss coaching changed earned hold credit");
    game.update(0.0, kDt, kDt, quiet);
    if (!checkHoldCoachInstruction(game, quiet, Guidance::Acquiring, "SETTLE") ||
        game.holdProgressSeconds() != accrued) return fail("reacquisition was described as physical movement");
    game.update(0.0, kDt, kDt, quiet);
    if (!checkHoldCoachInstruction(game, quiet, Guidance::Holding, "HOLD BOTH")) return false;
    accrued = game.holdProgressSeconds();
    game.breakKinematicContinuity(mdojo::KinematicContinuityBreak::SampleGap);
    game.update(0.0, kDt, 0.0f, quiet);
    if (!checkHoldCoachInstruction(game, quiet, Guidance::Acquiring, "SETTLE") ||
        game.holdProgressSeconds() != accrued) return false;
    game.update(0.0, kDt, kDt, quiet);
    return checkHoldCoachInstruction(game, quiet, Guidance::Holding, "HOLD BOTH");
}

bool checkNeutralHoldCoachIgnoresOffHandMotion() {
    using Guidance = FlowGuideMode::HoldGuidance;
    FlowGuideMode game;
    if (!enterHold(game)) return fail("neutral coach fixture did not enter a hold");
    auto quiet = supportedHoldFrame();
    for (int i = 0; i < 2; ++i) game.update(0.0, kDt, kDt, quiet);
    float before = game.holdProgressSeconds();
    quiet.leftControllerPose.position[0] += 0.01f;
    game.update(0.0, kDt, kDt, quiet);
    if (!checkHoldCoachInstruction(game, quiet, Guidance::Holding, "HOLD STILL") ||
        game.holdProgressSeconds() <= before) return fail("neutral coaching introduced an off-hand motion gate");
    before = game.holdProgressSeconds();
    quiet.leftControllerTracked = 0;
    game.update(0.0, kDt, kDt, quiet);
    return checkHoldCoachInstruction(game, quiet, Guidance::Holding, "HOLD STILL") &&
                   game.holdProgressSeconds() > before
               ? true : fail("neutral coaching introduced an off-hand tracking requirement");
}

bool checkMalformedTuningFallsBackToPlayableNeutralFlow() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    for (const auto malformed : {mdojo::SessionTuning{nan, nan, nan},
                                 mdojo::SessionTuning{inf, -inf, inf}}) {
        FlowGuideMode game(1);
        game.setSessionTuning(malformed);
        if (!std::isfinite(game.breathCycleSeconds()) ||
            game.breathCycleSeconds() != FlowGuideMode::kBreathCycleSeconds) {
            return fail("malformed tuning poisoned Flow breathing or invented focused pacing");
        }
        if (!enterHold(game)) return fail("malformed tuning disabled reachable Flow stations");
        const auto quiet = frameTouchingStation(FlowStation::Centre);
        for (int i = 0; i < 240 && game.holding(); ++i) {
            game.update(0.0, kDt, kDt, quiet);
            const auto view = mdojo::makeSessionReadView(game);
            if (!std::isfinite(view.targetGuidancePhase01) || view.targetGuidancePhase01 < 0.0f ||
                view.targetGuidancePhase01 >= 1.0f || view.combat.available) {
                return fail("malformed tuning reached presentation as invalid breath phase or combat state");
            }
        }
        if (!game.runComplete() || game.holdsCompleted() != 1 ||
            game.touches() != FlowGuideMode::kSequence.size() ||
            game.summary().defeated || game.presentationCues().size() != 1 ||
            game.presentationCues()[0].id != mdojo::CueId::WellnessHoldComplete) {
            return fail("neutral fallback failed its ordinary one-hand exercise and completion cue");
        }
    }
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkSequenceAdvancesAndCompletesOneCycle() && ok;
    ok = checkNeverEntersAFailureStateAndArenaStaysEmpty() && ok;
    ok = checkHudLevelLabelReflectsCurrentStation() && ok;
    ok = checkBreathGuidancePhaseAdvancesOnlyWithWorldTracking() && ok;
    ok = checkWellnessMilestonesEmitFrameScopedSpatialCues() && ok;
    ok = checkReachFocusTightensOnlyExtremityStations() && ok;
    ok = checkSmoothnessFocusOpensProactiveBreathPacing() && ok;
    ok = checkSymmetryFocusGatesOnlyExtremityStations() && ok;
    ok = checkJerkyFlowInsertsABreathPauseBetweenStations() && ok;
    ok = checkSmoothFlowIsNeverThrottledEvenPastTheGate() && ok;
    ok = checkMeasuredFlowPacingIsDeterministic() && ok;
    ok = checkStillnessHoldGatesTheNextCycle() && ok;
    ok = checkFidgetingRestartsTheHoldButKeepsTheSession() && ok;
    ok = checkTrackingLossPausesTheHoldWithoutResettingIt() && ok;
    ok = checkHeadTrackingLossPreservesMarkerAndHold() && ok;
    ok = checkBilateralHoldRequiresQuietInBothHandsAndCompletesOnce() && ok;
    ok = checkBilateralHoldDropoutsAndContinuityPauseWithoutCredit() && ok;
    ok = checkBilateralHoldDistinguishesPostureFromTrackingJumps() && ok;
    ok = checkSubthresholdSymmetryKeepsOneHandHold() && ok;
    ok = checkLevelBodyPositionIsSharedWithGuard() && ok;
    ok = checkFacingRelativeStationsAndBilateralCompletion() && ok;
    ok = checkFacingRelativeMarkerIgnoresTiltAndSurvivesHeadLoss() && ok;
    ok = checkFacingRelativeStationsComposeWithNavigationOnce() && ok;
    ok = checkNavigationPausesHoldsWithoutChangingRawMovement() && ok;
    ok = checkTurnedHoldDistinguishesGapsSourcesAndHeadLoss() && ok;
    ok = checkNavigationNotificationsStaySeparateFromSourceLifecycle() && ok;
    ok = checkHoldCoachGuidesSaberMotionAndReturn() && ok;
    ok = checkHoldCoachDistinguishesOffHandAndBothHands() && ok;
    ok = checkHoldCoachExplainsPausesAndRecovers() && ok;
    ok = checkNeutralHoldCoachIgnoresOffHandMotion() && ok;
    ok = checkMalformedTuningFallsBackToPlayableNeutralFlow() && ok;
    if (!ok) return 1;
    std::printf("wellness flow contract ok\n");
    return 0;
}
