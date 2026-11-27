#pragma once
#include "tracking/MockQuestViewPose.h"

// Scripted tracking for desktop runs without an XR runtime.
// Concept mined from MeTaDoJoXR src/core/ScriptedTrackingScenarios.cpp
// (scenarioSaberSwingHorizontal): a standing user swinging the right
// hand through a horizontal arc, so the saber/target loop and the
// recorder are exercisable end-to-end without hardware.

#include <cmath>
#include <optional>

#include "tracking/BodyCalibration.h"
#include "xr/XRTrackingSource.h"

namespace mdojo {

// Authored scale for the deterministic mock body. The lead hand's nominal
// radius is sqrt(0.55^2 + 0.45^2) ~= 0.71 m from the 1.70 m head to the
// 1.25 m grip. Keep the denominator explicit so review never mistakes a
// synthetic trajectory extremum for inferred human anthropometry.
inline constexpr float kMockReachReferenceM = 0.71f;

[[nodiscard]] inline BodyCalibration mockBodyCalibration() noexcept {
    return makeReachReferenceCalibration(
        kMockReachReferenceM, BodyCalibrationSource::SyntheticAuthored);
}

inline XRSample mockSaberSwingSample(double t) {
    XRSample s;
    s.sourceTimestampNs = static_cast<int64_t>(t * 1.0e9);

    s.headTracked = true;
    s.head.position[0] = 0.0f;
    s.head.position[1] = 1.70f;
    s.head.position[2] = 0.0f;

    // Right hand: horizontal arc sweeping ±60° in front of the user,
    // elbow height, blade orientation yawing with the sweep.
    const float sweep = 1.05f * std::sin(static_cast<float>(t) * 2.2f);  // rad
    const float reach = 0.55f;
    s.rightTracked = true;
    s.rightPose.position[0] = reach * std::sin(sweep);
    s.rightPose.position[1] = 1.25f;
    s.rightPose.position[2] = -reach * std::cos(sweep);
    // Quaternion for yaw around +Y by `sweep`: (0, sin(a/2), 0, cos(a/2)).
    s.rightPose.orientation[1] = std::sin(sweep * 0.5f);
    s.rightPose.orientation[3] = std::cos(sweep * 0.5f);
    s.rightState.trigger = (std::sin(static_cast<float>(t) * 0.9f) > 0.6f) ? 1.0f : 0.0f;

    // Left hand: a slow guard-idle sway around the hip rest, phase-offset
    // from the saber arm. Deliberately low amplitude and ALWAYS below the
    // off-hand guard-arm band (MovementCoverage::kOffHandRaiseBandM, 0.55 m
    // under the 1.70 m head -> "raised" means y >= 1.15; this hand peaks at
    // 1.00), so gameplay behavior is unchanged — the sway exists so the
    // analytics layer (hand travel, asymmetry index, reach-map symmetry)
    // receives real off-hand motion on hardware-free runs instead of the
    // degenerate constant point it saw before. Pure function of t, like the
    // rest of this sample: replays and repeat runs stay bit-identical.
    const float sway = static_cast<float>(t) * 1.3f;
    s.leftTracked = true;
    s.leftPose.position[0] = -0.25f + 0.10f * std::sin(sway);
    s.leftPose.position[1] = 0.95f + 0.05f * std::sin(sway * 0.7f + 1.0f);
    s.leftPose.position[2] = -0.10f - 0.08f * std::cos(sway);

    return s;
}

// Fixed device-test route, explicitly persisted as MockSaber + synthetic body.
// No runtime tracking/controller action or physical haptic is consulted.
inline XRSample mockQuestAutomationSample(double t, std::optional<float> fixedHeadYaw = std::nullopt,
                                         double headYawStartSeconds = 0.0, MockQuestViewPose viewPose = {}) {
    XRSample s = mockSaberSwingSample(t);
    const float yaw = fixedHeadYaw ? (t < headYawStartSeconds ? 0.0f : *fixedHeadYaw)
        : (t < 3.0 ? 0.0f : t < 7.0 ? -0.60f
        : t < 11.0 ? 0.60f : t < 14.0 ? 0.0f : -0.60f);
    s.head.orientation[1] = std::sin(yaw * 0.5f);
    s.head.orientation[3] = std::cos(yaw * 0.5f);
    if (fixedHeadYaw && t >= headYawStartSeconds && viewPose != MockQuestViewPose{}) {
        const float sy=std::sin(yaw*.5f), cy=std::cos(yaw*.5f);
        const float sp=std::sin(viewPose.pitchRadians*.5f), cp=std::cos(viewPose.pitchRadians*.5f);
        s.head.orientation[0]=cy*sp; s.head.orientation[1]=sy*cp;
        s.head.orientation[2]=-sy*sp; s.head.orientation[3]=cy*cp;
        s.head.position[0]=viewPose.x; s.head.position[1]=viewPose.headHeightM; s.head.position[2]=viewPose.z;
    }
    // Sweep slowly through the two authored lateral lanes; vertical blade
    // contact uses the same canonical emitter/tip contract as normal Basic.
    s.rightPose.position[0] = 0.95f * std::cos(static_cast<float>(t) * 1.57079633f);
    s.rightPose.position[1] = 1.35f;
    s.rightPose.position[2] = 0.25f;
    s.rightPose.orientation[1] = 0.0f;
    s.rightPose.orientation[3] = 1.0f;
    s.rightState = {};
    s.leftState = {};
    // Fixed-view diagnostics first acquire the ordinary forward encounter/room
    // anchor, then turn the head only. Hands keep cutting its world-fixed targets.
    return s;
}

// A deterministic hardware-free two-hand drill. The right-hand saber path is
// unchanged; the left hand alternates between its normal low rest and a
// clearly raised guard, then returns to rest. This gives desktop preview,
// recording, replay, and posture analytics a repeatable source that exercises
// the same physical guard pose a live player can use. It is opt-in, so the
// default mock scenario and its established gameplay balance stay unchanged.
inline XRSample mockGuardDrillSample(double t) {
    XRSample s = mockSaberSwingSample(t);
    const float phase = std::fmod(static_cast<float>(t), 6.0f);
    const bool guarding = phase >= 2.0f && phase < 4.0f;
    if (!guarding) return s;

    // A small sweep keeps the guard visible as an intentional pose rather
    // than a static marker. y=1.28 is safely within BodyPosture's raised band
    // for the 1.70m mock head, while remaining below the face.
    const float guardSway = static_cast<float>(t) * 1.6f;
    s.leftPose.position[0] = -0.30f + 0.06f * std::sin(guardSway);
    s.leftPose.position[1] = 1.28f + 0.04f * std::sin(guardSway * 0.5f);
    s.leftPose.position[2] = -0.36f + 0.05f * std::cos(guardSway);
    s.leftState.grip = 1.0f;
    return s;
}

// Hardware-free fault-injection interval for preview and recorder testing.
// The source pose remains deterministic, but both controller validity bits are
// false for 0.75 seconds near the end of each eight-second cycle. Keeping the
// head valid models a common controller-only loss and lets gameplay/HUD test
// their normal tracking-loss behavior without inventing a separate source or
// altering persisted source provenance.
inline bool mockControllerDropoutActive(double t) {
    constexpr double kCycleSeconds = 8.0;
    constexpr double kDropoutStartSeconds = 6.0;
    constexpr double kDropoutEndSeconds = 6.75;
    const double phase = std::fmod(t, kCycleSeconds);
    return phase >= kDropoutStartSeconds && phase < kDropoutEndSeconds;
}

inline void applyMockControllerDropout(XRSample& sample, double t) {
    if (!mockControllerDropoutActive(t)) return;
    sample.leftTracked = false;
    sample.rightTracked = false;
}

// Headset loss is deliberately a separate interval from controller loss. It
// gives the desktop preview one deterministic way to exercise head-dependent
// gameplay gates and presentation continuity without fabricating replacement
// coordinates or changing the sample's source provenance.
inline bool mockHeadsetDropoutActive(double t) {
    constexpr double kCycleSeconds = 8.0;
    constexpr double kDropoutStartSeconds = 2.0;
    constexpr double kDropoutEndSeconds = 2.75;
    const double phase = std::fmod(t, kCycleSeconds);
    return phase >= kDropoutStartSeconds && phase < kDropoutEndSeconds;
}

inline void applyMockHeadsetDropout(XRSample& sample, double t) {
    if (!mockHeadsetDropoutActive(t)) return;
    sample.headTracked = false;
}

}  // namespace mdojo
