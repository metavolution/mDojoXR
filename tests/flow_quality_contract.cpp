#include <cmath>
#include <cstdio>

#include <glm/glm.hpp>

#include "movement/FlowQuality.h"
#include "movement/MovementCoverage.h"

// Contract for the motion-quality analytics (movement/FlowQuality.h):
//   - a smooth sinusoidal arc scores near 1.0; the same arc with high-
//     frequency jitter layered on scores near 0.0 (the separation the
//     smoothness measure exists for);
//   - a static session accrues stillness and NO smoothness verdict;
//   - a tracking teleport neither spikes peak speed nor scores as motion,
//     and a dropout breaks velocity continuity (pause, don't penalise);
//   - the whole pipeline is deterministic (two identical runs, bit-equal);
//   - the summary flows out through MovementCoverage with the verdict gate.

namespace {

using mdojo::FlowQuality;
using mdojo::TrackingFrame;

constexpr float kDt = 1.0f / 60.0f;

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

TrackingFrame handFrame(const glm::vec3& hand, bool tracked = true) {
    TrackingFrame f;
    f.headsetTracked = 1;
    f.headsetPose.position[1] = 1.7f;
    f.rightControllerTracked = tracked ? 1 : 0;
    f.rightControllerPose.position[0] = hand.x;
    f.rightControllerPose.position[1] = hand.y;
    f.rightControllerPose.position[2] = hand.z;
    return f;
}

// Lateral arc at angular rate w (rad/s), amplitude a (m), with optional
// jitter layered on top — the two motion archetypes the score separates.
glm::vec3 arcHand(float t, float w, float a, float jitterW = 0.0f, float jitterA = 0.0f) {
    return glm::vec3(a * std::sin(w * t) + jitterA * std::sin(jitterW * t),
                     1.35f,
                     -0.45f);
}

bool checkSmoothArcScoresHighAndJitterScoresLow() {
    FlowQuality smooth, jerky;
    for (int i = 0; i < 60 * 30; ++i) {  // 30 s each
        const float t = static_cast<float>(i) * kDt;
        // 2 rad/s, 0.4 m sweep: a relaxed full-arm arc (|a|/|v| = 2).
        smooth.update(kDt, handFrame(arcHand(t, 2.0f, 0.4f)));
        // Same arc plus 2 cm of 15 Hz tremor: acceleration explodes
        // (w^2 scaling) while speed barely grows.
        jerky.update(kDt, handFrame(arcHand(t, 2.0f, 0.4f, 94.2f, 0.02f)));
    }
    if (smooth.flowSampleSeconds() < 20.0f) {
        return fail("smooth arc did not accumulate sampled motion time");
    }
    if (smooth.smoothness01() < 0.85f) {
        std::fprintf(stderr, "FAIL: smooth arc scored %.3f, expected > 0.85\n",
                     smooth.smoothness01());
        return false;
    }
    if (jerky.smoothness01() > 0.25f) {
        std::fprintf(stderr, "FAIL: jittery arc scored %.3f, expected < 0.25\n",
                     jerky.smoothness01());
        return false;
    }
    // Peak speed sanity: the smooth arc's true peak is w*a = 0.8 m/s.
    if (smooth.peakSpeedMps() < 0.7f || smooth.peakSpeedMps() > 0.9f) {
        std::fprintf(stderr, "FAIL: smooth arc peak speed %.3f, expected ~0.8\n",
                     smooth.peakSpeedMps());
        return false;
    }
    return true;
}

bool checkStaticSessionGetsStillnessNotAVerdict() {
    FlowQuality flow;
    const glm::vec3 rest(0.05f, 1.45f, -0.2f);
    for (int i = 0; i < 60 * 10; ++i) flow.update(kDt, handFrame(rest));
    if (flow.flowSampleSeconds() != 0.0f) {
        return fail("a static hand sampled smoothness (verdict from nothing)");
    }
    if (flow.stillSeconds() < 9.0f) {
        return fail("a static session accrued no stillness");
    }
    return true;
}

bool checkTeleportAndDropoutAreNeverScored() {
    FlowQuality flow;
    flow.update(kDt, handFrame(glm::vec3(0.0f, 1.35f, -0.4f)));
    flow.update(kDt, handFrame(glm::vec3(2.0f, 1.35f, -0.4f)));  // 2 m teleport
    if (flow.peakSpeedMps() != 0.0f) {
        return fail("a tracking teleport registered as hand speed");
    }
    // Dropout, then re-acquire far away: the jump must not count either.
    flow.update(kDt, handFrame(glm::vec3(0.0f), false));
    flow.update(kDt, handFrame(glm::vec3(2.3f, 1.35f, -0.4f)));
    flow.update(kDt, handFrame(glm::vec3(2.3f, 1.35f, -0.4f)));
    if (flow.peakSpeedMps() > 0.01f) {
        return fail("a post-dropout re-acquire jump registered as motion");
    }
    return true;
}

bool checkSourceBoundaryReanchorsKinematics() {
    mdojo::MovementCoverage movement;
    // Two source-local samples establish 0.20 m of ordinary travel.
    movement.update(kDt, handFrame(glm::vec3(0.00f, 1.35f, -0.4f)));
    movement.update(kDt, handFrame(glm::vec3(0.20f, 1.35f, -0.4f)));
    // A new source may use a nearby but different origin. Its first pose must
    // anchor, not contribute another 0.25 m to the prior source's path.
    movement.breakKinematicContinuity();
    movement.update(kDt, handFrame(glm::vec3(0.45f, 1.35f, -0.4f)));
    movement.update(kDt, handFrame(glm::vec3(0.55f, 1.35f, -0.4f)));
    const mdojo::MovementSummary summary = movement.summary();
    if (std::fabs(summary.rightHandTravelM - 0.30f) > 0.001f) {
        return fail("source boundary was counted as hand travel");
    }
    return true;
}

bool checkDeterministicSummaryThroughMovementCoverage() {
    mdojo::MovementCoverage a, b;
    for (int i = 0; i < 60 * 30; ++i) {
        const float t = static_cast<float>(i) * kDt;
        const TrackingFrame f = handFrame(arcHand(t, 2.0f, 0.4f));
        a.update(kDt, f);
        b.update(kDt, f);
    }
    const mdojo::MovementSummary sa = a.summary();
    const mdojo::MovementSummary sb = b.summary();
    if (sa.flowSmoothness01 != sb.flowSmoothness01 ||
        sa.flowSampleSeconds != sb.flowSampleSeconds ||
        sa.peakHandSpeedMps != sb.peakHandSpeedMps ||
        sa.stillnessSeconds != sb.stillnessSeconds) {
        return fail("identical runs produced different flow summaries");
    }
    if (sa.flowSmoothness01 < 0.85f) {
        return fail("flow verdict did not flow out through MovementCoverage");
    }

    // Verdict gate: a run shorter than kMinVerdictSeconds of motion must
    // persist 0 smoothness while still reporting its (small) sample time.
    mdojo::MovementCoverage brief;
    for (int i = 0; i < 60 * 2; ++i) {  // 2 s < the 5 s gate
        const float t = static_cast<float>(i) * kDt;
        brief.update(kDt, handFrame(arcHand(t, 2.0f, 0.4f)));
    }
    const mdojo::MovementSummary sBrief = brief.summary();
    if (sBrief.flowSampleSeconds >= FlowQuality::kMinVerdictSeconds) {
        return fail("2 s of motion should sit below the verdict gate");
    }
    if (sBrief.flowSmoothness01 != 0.0f) {
        return fail("below-gate session persisted a smoothness verdict");
    }
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkSmoothArcScoresHighAndJitterScoresLow() && ok;
    ok = checkStaticSessionGetsStillnessNotAVerdict() && ok;
    ok = checkTeleportAndDropoutAreNeverScored() && ok;
    ok = checkSourceBoundaryReanchorsKinematics() && ok;
    ok = checkDeterministicSummaryThroughMovementCoverage() && ok;
    if (!ok) return 1;
    std::printf("flow quality contract ok\n");
    return 0;
}
