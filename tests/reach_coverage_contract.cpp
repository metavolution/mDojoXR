// Contract: movement/ReachCoverage.h + SimpleDojoMode's adaptive target
// placement (analytics-driven target warping v1).
//
// Headless, engine-free: drives synthetic TrackingFrames and asserts on the
// dwell grid, the focus hint, and the warped spawn — including the yaw case
// that identity-orientation mock sources can never exercise (a hand held in
// front of a TURNED head must bin as "front", not "behind").

#include <cmath>
#include <cstdio>

#include <glm/glm.hpp>

#include "gameplay/SimpleDojoMode.h"
#include "movement/ReachCoverage.h"

namespace {

using mdojo::ReachCoverage;
using mdojo::ReachFocusHint;
using mdojo::TrackingFrame;

bool near(float a, float b, float eps = 1e-3f) {
    return std::fabs(a - b) <= eps;
}

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

// A tracked frame with the head at (0, 1.6, 0) and the right hand at an
// absolute position. yawDeg turns the head about +Y (0 = facing world -Z).
TrackingFrame frameAt(const glm::vec3& hand, float yawDeg = 0.0f) {
    TrackingFrame f;
    f.headsetTracked         = 1;
    f.rightControllerTracked = 1;
    f.headsetPose.position[1] = 1.6f;
    const float half = glm::radians(yawDeg) * 0.5f;
    f.headsetPose.orientation[1] = std::sin(half);  // quat about +Y
    f.headsetPose.orientation[3] = std::cos(half);
    f.rightControllerPose.position[0] = hand.x;
    f.rightControllerPose.position[1] = hand.y;
    f.rightControllerPose.position[2] = hand.z;
    f.rightControllerPose.orientation[3] = 1.0f;
    return f;
}

void drive(ReachCoverage& rc, const TrackingFrame& f, int frames, float dt = 0.01f) {
    // Reach evidence describes observed intervals, not isolated endpoints.
    // Seed an explicit t0 anchor, then drive `frames` complete intervals.
    rc.update(0.0f, f);
    for (int i = 0; i < frames; ++i) rc.update(dt, f);
}

// Front-low relative to the head: 0.5 m ahead, 0.5 m below eye level.
const glm::vec3 kFrontLowHand{0.0f, 1.1f, -0.5f};

bool checkDwellBinning() {
    ReachCoverage rc;
    drive(rc, frameAt(kFrontLowHand), 100);  // 1.0 s

    // elevation asin(-0.5/0.707) ~ -45deg -> band 0 (low); azimuth 0 -> sector 0.
    if (!near(rc.dwellSeconds(0, 0), 1.0f))
        return fail("front-low dwell did not accumulate in sector 0 / band 0");
    if (!near(rc.trackedSeconds(), 1.0f))
        return fail("trackedSeconds should equal driven time");

    // Nothing leaked into any other cell.
    float other = 0.0f;
    for (int s = 0; s < ReachCoverage::kSectors; ++s)
        for (int b = 0; b < ReachCoverage::kBands; ++b)
            if (!(s == 0 && b == 0)) other += rc.dwellSeconds(s, b);
    if (other != 0.0f) return fail("dwell leaked into unrelated cells");
    return true;
}

bool checkYawNormalization() {
    // Head turned 90deg LEFT (facing world -X), hand held in front of the
    // face at the same relative front-low offset: world (-0.5, 1.1, 0).
    ReachCoverage rc;
    drive(rc, frameAt(glm::vec3(-0.5f, 1.1f, 0.0f), 90.0f), 100);
    if (!near(rc.dwellSeconds(0, 0), 1.0f))
        return fail("turned-head front-low reach must still bin as front (sector 0)");

    // And the mirror mistake: the same world position with an UNTURNED head
    // is the player's left, not front.
    ReachCoverage rc2;
    drive(rc2, frameAt(glm::vec3(-0.5f, 1.1f, 0.0f), 0.0f), 100);
    if (rc2.dwellSeconds(0, 0) != 0.0f)
        return fail("untracked-yaw control: left-side reach must not bin as front");
    if (!near(rc2.dwellSeconds(6, 0), 1.0f))
        return fail("left-side reach should bin as sector 6 (left), low band");
    return true;
}

bool checkRestAndTrackingLossPause() {
    ReachCoverage rc;
    // Hand at rest just below the head, inside the min-reach sphere.
    drive(rc, frameAt(glm::vec3(0.0f, 1.5f, 0.0f)), 50);
    for (int s = 0; s < ReachCoverage::kSectors; ++s)
        for (int b = 0; b < ReachCoverage::kBands; ++b)
            if (rc.dwellSeconds(s, b) != 0.0f)
                return fail("resting hand inside kMinReachM must not accrue dwell");

    // Tracking loss pauses everything, including trackedSeconds.
    const float before = rc.trackedSeconds();
    TrackingFrame lost = frameAt(kFrontLowHand);
    lost.rightControllerTracked = 0;
    drive(rc, lost, 50);
    if (rc.trackedSeconds() != before)
        return fail("tracking loss must pause, not accrue, trackedSeconds");

    // The first tracked endpoint after the gap only re-anchors; the following
    // interval is the first one that can truthfully count as observed.
    TrackingFrame reacquired = frameAt(kFrontLowHand);
    rc.update(0.01f, reacquired);
    if (rc.trackedSeconds() != before)
        return fail("reacquisition endpoint must not backfill the unobserved gap");
    rc.update(0.01f, reacquired);
    if (!near(rc.trackedSeconds(), before + 0.01f))
        return fail("continuous interval after reacquisition did not resume evidence");
    return true;
}

bool checkFocusHintWarmupAndDirection() {
    ReachCoverage rc;
    if (rc.focusHint().valid) return fail("hint must be invalid before any tracking");

    drive(rc, frameAt(kFrontLowHand), 100);  // 1 s trained, front-low only
    const ReachFocusHint early = rc.focusHint();
    if (!early.valid) return fail("hint should be valid once cells are dead");
    if (!near(early.confidence, 1.0f / ReachCoverage::kWarmupSeconds, 1e-2f))
        return fail("confidence should ramp linearly during warmup");
    if (!near(glm::length(early.direction), 1.0f))
        return fail("hint direction must be unit length");
    // Deterministic tie-break across all-zero cells: earliest envelope cell,
    // sector 6 (left) / band 0 (low) -> direction left and downward.
    if (!(early.direction.x < -0.5f && early.direction.y < 0.0f))
        return fail("hint should point at the left-low dead cell (tie-break order)");
    if (!near(early.head.y, 1.6f)) return fail("hint head anchor mismatch");

    drive(rc, frameAt(kFrontLowHand), 2000);  // past warmup (21 s total)
    if (!near(rc.focusHint().confidence, 1.0f))
        return fail("confidence should saturate at 1 after warmup");
    return true;
}

bool checkCoveredEnvelopeYieldsNoHint() {
    ReachCoverage rc;
    // Visit every front-envelope cell (5 sectors x 4 bands) past the
    // visited threshold, via each cell's centroid direction at 0.5 m.
    static constexpr int kEnvelope[5] = {6, 7, 0, 1, 2};
    static constexpr float kBandCentreDeg[4] = {-35.0f, 0.0f, 30.0f, 60.0f};
    const glm::vec3 head(0.0f, 1.6f, 0.0f);
    for (int si = 0; si < 5; ++si) {
        for (int b = 0; b < 4; ++b) {
            const float az = glm::radians(45.0f * kEnvelope[si]);
            const float el = glm::radians(kBandCentreDeg[b]);
            const glm::vec3 dir(std::cos(el) * std::sin(az), std::sin(el),
                                -std::cos(el) * std::cos(az));
            drive(rc, frameAt(head + dir * 0.5f), 60);  // 0.6 s > kVisitedSeconds
        }
    }
    if (rc.focusHint().valid)
        return fail("a fully visited envelope must yield no (invalid) hint");
    return true;
}

// ── Adaptive spawn in SimpleDojoMode ─────────────────────────────────────

struct WarpTrace {
    mdojo::SessionTuning tuning{};
    glm::vec3 head{0.0f, 1.6f, 0.0f};
    float yawDeg = 0.0f;
    unsigned warmupIntervals = 2100;
    bool observe = true;
    bool coverLeftEnvelope = false;
    std::size_t lane = 0;
    unsigned respawns = 1;
};

struct WarpSessionResult {
    glm::vec3 world{}, authored{}, authoredPull{};
    float confidence = 0.0f;
};

bool insideTargetBox(const glm::vec3& p) {
    const auto lo = mdojo::BasicEncounterLayout::kTargetMin;
    const auto hi = mdojo::BasicEncounterLayout::kTargetMax;
    constexpr float eps = 1e-4f; // inverse yaw transform can round at a clamped face
    return p.x >= lo.x-eps && p.x <= hi.x+eps &&
           p.y >= lo.y-eps && p.y <= hi.y+eps &&
           p.z >= lo.z-eps && p.z <= hi.z+eps;
}

bool insideTargetLane(const glm::vec3& p, std::size_t lane) {
    constexpr float eps = 1e-4f;
    return insideTargetBox(p) && (lane == 0
        ? p.x >= mdojo::BasicEncounterLayout::kTargetLaneInnerX - eps
        : p.x <= -mdojo::BasicEncounterLayout::kTargetLaneInnerX + eps);
}

glm::vec3 respawnAuthoredSpot(const WarpTrace& trace) {
    return mdojo::BasicEncounterLayout::kTargetSpots[
        (trace.lane + trace.respawns * mdojo::BasicEncounterLayout::kPracticeTargetCount) %
        mdojo::BasicEncounterLayout::kTargetSpots.size()];
}

// Observation and rules have separate clocks. Warm reach with rules paused so
// unrelated combat cannot defeat the player and freeze the respawn under test.
// Cut/respawn still use the real mode rules; no target or combat state is forged.
bool runWarpSession(WarpSessionResult& result, const WarpTrace& trace = {}) {
    if (trace.lane >= mdojo::BasicEncounterLayout::kPracticeTargetCount ||
        trace.respawns == 0 || trace.respawns > 3)
        return fail("fixture needs a valid lane and bounded respawn count");
    mdojo::SimpleDojoMode game;
    auto target = [&]() -> const mdojo::Target& {
        return game.practiceTargets()[trace.lane];
    };
    game.setSessionTuning(trace.tuning);
    constexpr float dt = 0.01f;
    const auto rotation = glm::angleAxis(glm::radians(trace.yawDeg), glm::vec3(0,1,0));
    auto sampleAt = [&](const glm::vec3& handOffset) {
        TrackingFrame frame = frameAt({});
        const glm::vec3 hand = trace.head + rotation * handOffset;
        for (int axis = 0; axis < 3; ++axis) {
            frame.headsetPose.position[axis] = trace.head[axis];
            frame.rightControllerPose.position[axis] = hand[axis];
        }
        for (int axis = 0; axis < 4; ++axis) {
            frame.headsetPose.orientation[axis] = rotation[axis];
            frame.rightControllerPose.orientation[axis] = rotation[axis];
        }
        frame.sourceKind = static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber);
        return frame;
    };
    const TrackingFrame lowSwing = sampleAt({0.0f,-0.5f,-0.5f});
    mdojo::BasicEncounterFrame encounter;
    if (!encounter.acquire(lowSwing)) return fail("fixture failed to acquire its encounter frame");
    double t = 0.0;
    uint64_t index = 0;
    auto step = [&](TrackingFrame frame, float rulesDt, float observationDt) {
        frame.frameIndex = index++;
        frame.appTimeSeconds = t;
        frame.sourceTimestampNs = static_cast<int64_t>(t * 1e9);
        game.update(t, rulesDt, observationDt, frame);
        t += dt;
    };
    step(lowSwing, dt, 0.0f); // first observed endpoint anchors, contributes no interval
    if (game.practiceTargets().size() != mdojo::BasicEncounterLayout::kPracticeTargetCount)
        return fail("fixture requires the real two-target read view");
    const auto initial = mdojo::BasicEncounterLayout::kTargetSpots[trace.lane];
    const glm::vec3 expectedInitial = trace.head + rotation *
        (initial - mdojo::BasicEncounterLayout::kAuthoredHead);
    if (glm::length(target().position-expectedInitial) > 1e-4f)
        return fail("fixture initial target does not match its tracked encounter");
    const auto untouched = game.practiceTargets()[1 - trace.lane];
    auto otherTargetIntact = [&]() {
        const auto& other = game.practiceTargets()[1 - trace.lane];
        return other.alive && other.position == untouched.position && other.respawnIn == 0.0f;
    };

    if (trace.coverLeftEnvelope) {
        // Visit all left bands so the next dead cell is front-left/low.
        // Its diagonal pull exercises both bounded reach gain and lane limits.
        constexpr float elevations[] = {-35.0f,0.0f,30.0f,60.0f};
        for (float degrees : elevations) {
            const float elevation = glm::radians(degrees);
            const TrackingFrame left = sampleAt(
                glm::vec3(-std::cos(elevation),std::sin(elevation),0.0f)*0.5f);
            for (unsigned i = 0; i < 60; ++i)
                step(left, 0.0f, trace.observe ? dt : 0.0f);
        }
    }
    for (unsigned i = 0; i < trace.warmupIntervals; ++i)
        step(lowSwing, 0.0f, trace.observe ? dt : 0.0f);
    if (!target().alive || game.practiceRound().targetHits != 0 || game.recovering() ||
        !otherTargetIntact())
        return fail("warmup changed target progress or entered player recovery");
    if (trace.observe && trace.warmupIntervals >= 2100 &&
        (!game.reach().evidenceSufficient() || !near(game.reach().focusHint().confidence,1.0f)))
        return fail("fixture did not establish warmed continuous reach evidence");
    if (!trace.observe && game.reach().trackedSeconds() != 0.0f)
        return fail("unobserved source time fabricated reach evidence");

    // Place each selected target halfway along the canonical blade. Repeat
    // through the lane's ring wrap; the other target must remain independent.
    const glm::vec3 bladeForward = rotation * glm::vec3(0,0,-1);
    const float middle = mdojo::SaberController::kEmitterOffsetFromGrip +
                         0.5f * mdojo::SaberController::kBladeLength;
    const unsigned maxRespawnSteps = static_cast<unsigned>(
        std::ceil(mdojo::SimpleDojoMode::kRespawnSeconds / dt)) + 2;
    for (unsigned action = 1; action <= trace.respawns; ++action) {
        TrackingFrame cut = sampleAt({});
        const glm::vec3 grip = target().position - bladeForward * middle;
        for (int axis = 0; axis < 3; ++axis) cut.rightControllerPose.position[axis] = grip[axis];
        const auto blade = mdojo::saberBladeFromGripPose(cut.rightControllerPose,
            mdojo::SaberController::kEmitterOffsetFromGrip, mdojo::SaberController::kBladeLength);
        if (mdojo::segmentPointDistance(blade,target().position) > 1e-4f)
            return fail("fixture cut pose missed the canonical blade segment");
        step(cut, dt, trace.observe ? dt : 0.0f);
        if (target().alive || game.practiceRound().targetHits != action || !otherTargetIntact())
            return fail("cut must affect exactly the selected practice lane");
        for (unsigned i = 0; i < maxRespawnSteps && !target().alive; ++i)
            step(lowSwing, dt, trace.observe ? dt : 0.0f);
        if (!target().alive || game.practiceRound().targetHits != action || game.recovering() ||
            !otherTargetIntact() || !insideTargetLane(encounter.toAuthored(target().position), trace.lane))
            return fail("bounded respawn must preserve its lane and the untouched target");
    }

    const auto hint = game.reach().focusHint();
    result.world = target().position;
    result.authored = encounter.toAuthored(result.world);
    result.authoredPull = encounter.toAuthored(
        hint.head + hint.direction * mdojo::SimpleDojoMode::kWarpReachM);
    result.confidence = hint.confidence;
    return true;
}

bool checkWarpedSpawn() {
    for (std::size_t lane = 0; lane < mdojo::BasicEncounterLayout::kPracticeTargetCount; ++lane) {
        WarpTrace trace;
        trace.lane = lane;
        const auto authored = respawnAuthoredSpot(trace);
        WarpSessionResult got, again;
        if (!runWarpSession(got,trace) || !runWarpSession(again,trace)) return false;
        if (glm::length(got.authored - authored) < 0.02f)
            return fail("post-warmup respawn should be warped away from its own authored spot");
        if (!insideTargetLane(got.authored,lane)) return fail("warped spawn escaped its lateral lane");
        // A left cold-cell pull can move a left target inward. Direction is
        // relative to the actual authored spot, not a hard-coded sign of X.
        if (glm::dot(got.authored-authored,got.authoredPull-authored) <= 0.0f)
            return fail("lane-constrained warp must move toward the cold reach region");
        // The cut itself contributes real dwell and can change a tied cold
        // cell. Check against the observed suggestion, not a stale low band.
        if ((got.authored.y-authored.y) * (got.authoredPull.y-authored.y) < -1e-4f)
            return fail("vertical warp must follow the current cold-cell suggestion");
        if (got.world != again.world) return fail("warped spawn must be replay-deterministic");
        trace.respawns = 2;
        if (!runWarpSession(got,trace) || !runWarpSession(again,trace)) return false;
        if (!insideTargetLane(got.authored,lane) || got.world != again.world)
            return fail("ring wrap must retain deterministic lane ownership");
    }
    return true;
}

bool checkReachFocusStrengthensWarpWithoutChangingItsBounds() {
    for (std::size_t lane = 0; lane < mdojo::BasicEncounterLayout::kPracticeTargetCount; ++lane) {
        WarpTrace trace;
        trace.lane = lane;
        trace.coverLeftEnvelope = true;
        WarpSessionResult neutral, focused, again;
        if (!runWarpSession(neutral,trace)) return false;
        trace.tuning.reachEmphasis = 1.0f;
        if (!runWarpSession(focused,trace) || !runWarpSession(again,trace)) return false;
        // A suggested cell may lie beyond the fair box or in the opposite lane.
        // Rules constrain the placed target, never the analytics suggestion.
        const auto authored = respawnAuthoredSpot(trace);
        if (glm::length(focused.authored-authored) <= glm::length(neutral.authored-authored)+0.01f)
            return fail("reach focus did not strengthen the existing target warp");
        if (!insideTargetLane(neutral.authored,lane) || !insideTargetLane(focused.authored,lane))
            return fail("reach-focused warp escaped its authored lane");
        if (focused.world != again.world)
            return fail("reach-focused target warp must remain replay-deterministic");
    }
    return true;
}

bool checkEncounterTransformPreservesWarp() {
    for (std::size_t lane = 0; lane < mdojo::BasicEncounterLayout::kPracticeTargetCount; ++lane) {
        for (float emphasis : {0.0f,1.0f}) {
            WarpTrace trace;
            trace.lane = lane;
            trace.tuning.reachEmphasis = emphasis;
            WarpSessionResult baseline, moved;
            if (!runWarpSession(baseline,trace)) return false;
            trace.head = {2.3f,1.1f,-3.4f}; // seated-height, translated tracking origin
            trace.yawDeg = 73.0f;
            if (!runWarpSession(moved,trace)) return false;
            if (glm::length(moved.authored-baseline.authored) > 1e-4f ||
                glm::length(moved.authoredPull-baseline.authoredPull) > 1e-4f ||
                !near(moved.confidence,baseline.confidence) || !insideTargetLane(moved.authored,lane))
                return fail("translated/yawed trace changed player-relative reach placement");
        }
    }
    return true;
}

bool checkColdAndUnavailableObservation() {
    for (std::size_t lane = 0; lane < mdojo::BasicEncounterLayout::kPracticeTargetCount; ++lane) {
        WarpTrace trace;
        trace.lane = lane;
        const auto authored = respawnAuthoredSpot(trace);
        trace.warmupIntervals = 0;
        WarpSessionResult cold, unavailable;
        if (!runWarpSession(cold,trace)) return false;
        // The real respawn wait also accrues observation; bound the small ramp
        // against its measured confidence rather than pretending only the cut counts.
        if (!(cold.confidence > 0.0f && cold.confidence < 0.05f))
            return fail("cold trace did not retain low observed-time confidence");
        const float maxShift = mdojo::SimpleDojoMode::kWarpStrength * cold.confidence *
                               glm::length(cold.authoredPull-authored);
        if (glm::length(cold.authored-authored) > maxShift + 1e-4f)
            return fail("cold respawn exceeded its observed-confidence displacement bound");
        trace.warmupIntervals = 2100;
        trace.observe = false;
        if (!runWarpSession(unavailable,trace)) return false;
        if (unavailable.confidence != 0.0f || glm::length(unavailable.authored-authored) > 1e-4f)
            return fail("elapsed source time without observation must not warp the authored spot");
    }

    mdojo::SimpleDojoMode game;
    TrackingFrame lost = frameAt(kFrontLowHand);
    lost.headsetTracked = lost.rightControllerTracked = 0;
    game.update(0.0,0.01f,0.01f,lost);
    if (game.practiceTarget() || game.reach().trackedSeconds() != 0.0f)
        return fail("missing tracking must not publish an encounter or reach evidence");
    return true;
}

}  // namespace

int main() {
    if (!checkDwellBinning()) return 1;
    if (!checkYawNormalization()) return 1;
    if (!checkRestAndTrackingLossPause()) return 1;
    if (!checkFocusHintWarmupAndDirection()) return 1;
    if (!checkCoveredEnvelopeYieldsNoHint()) return 1;
    if (!checkWarpedSpawn()) return 1;
    if (!checkReachFocusStrengthensWarpWithoutChangingItsBounds()) return 1;
    if (!checkEncounterTransformPreservesWarp()) return 1;
    if (!checkColdAndUnavailableObservation()) return 1;
    std::printf("reach coverage contract ok\n");
    return 0;
}
