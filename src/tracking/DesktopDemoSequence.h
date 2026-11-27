#pragma once

// ---------------------------------------------------------------------------
// [EDUCATIONAL: Deterministic Desktop Playable Demo & Interaction Choreography]
//
// Why implement the automated desktop playable demo at the `DesktopInputState`
// value boundary rather than injecting OS/X11 synthetic keystrokes or mutating
// `GameSystem` state directly?
//
//   1. Full-Stack Architectural Fidelity:
//      By emitting a pure `DesktopInputState` (normalized cursor aim in
//      [-1, 1]^2, WASD/QE locomotion axes, and LMB/MMB/RMB/F combat intent),
//      every frame of the automated demo flows through the exact same pipeline
//      as a human desktop player:
//        `DesktopInputState`
//          -> `DesktopTrackingSource::sample` (synthesizes 6-DoF head + dual
//             controller poses, including the RMB upright floating saber +
//             incoming laser auto-deflect solver)
//          -> `TrackingPipeline` (canonical `TrackingFrame` validation,
//             continuity, and `.mdojoxr` recording)
//          -> `SessionRuntime` / `BasicGameMode` (analytic swept-capsule saber
//             contact and melee target cuts)
//          -> `DojoPresentationSlice` -> `mGFX::Engine` render graph.
//
//   2. Basic demo v3 keeps the body stationary: Basic's encounter is anchored
//      once, so walking before the cuts moves the player past fixed targets.
//      Source-time phases settle/aim, sweep the lateral lanes with a level
//      blade and raised support hand, demonstrate explicit RMB assistance, then
//      pulse MMB/LMB and release all buttons. No pose reset or direct gameplay
//      command is used.
//      Manual locomotion remains available through the normal input override.
//
//   3. The benchmark keeps the original v1 trajectory below. Changing the
//      playable demo must not silently change an existing measured workload.
// ---------------------------------------------------------------------------

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

#include "tracking/DesktopInputState.h"

namespace mdojo {

enum class DesktopSequenceMode : std::uint8_t {
    Off = 0,
    BasicDemo = 1,
    Benchmark = 2,
    GalleryHover = 3,
};

// Diagnostic source time is tied to accepted steps, never GPU throughput.
// The first source sample retains the integrator's existing zero-delta rule.
[[nodiscard]] constexpr double desktopBenchmarkTime(std::uint32_t completedSteps) noexcept {
    return static_cast<double>(completedSteps) / 60.0;
}

[[nodiscard]] constexpr std::string_view desktopSequenceModeName(
    DesktopSequenceMode mode) noexcept {
    switch (mode) {
        case DesktopSequenceMode::Off:
            return "off";
        case DesktopSequenceMode::BasicDemo:
            return "basic-demo";
        case DesktopSequenceMode::Benchmark:
            return "benchmark";
        case DesktopSequenceMode::GalleryHover:
            return "gallery-hover";
    }
    return "off";
}

[[nodiscard]] constexpr std::string_view desktopSequenceWorkloadControl(
    DesktopSequenceMode mode) noexcept {
    switch (mode) {
        case DesktopSequenceMode::BasicDemo:
            return "scripted-desktop-basic-demo-v3-source-time";
        case DesktopSequenceMode::Benchmark:
            return "scripted-desktop-benchmark-v1-fixed-60hz-input";
        case DesktopSequenceMode::GalleryHover:
            return "scripted-desktop-gallery-hover-static-input";
        case DesktopSequenceMode::Off:
            return "existing-session-no-scripted-route";
    }
    return "existing-session-no-scripted-route";
}

[[nodiscard]] inline bool parseDesktopSequenceMode(
    std::string_view text, DesktopSequenceMode& out) noexcept {
    if (text == "benchmark") {
        out = DesktopSequenceMode::Benchmark;
        return true;
    }
    if (text == "gallery-hover") {
        out = DesktopSequenceMode::GalleryHover;
        return true;
    }
    if (text == "off" || text == "none") {
        out = DesktopSequenceMode::Off;
        return true;
    }
    if (text == "basic-demo" || text == "room01" || text == "demo") {
        out = DesktopSequenceMode::BasicDemo;
        return true;
    }
    return false;
}

// Frozen v1 input trajectory, selected only by the explicit fixed-step benchmark.
[[nodiscard]] inline DesktopInputState sampleDesktopBenchmarkSequence(
    std::uint32_t stepIndex, double elapsedSeconds) noexcept {
    DesktopInputState input{};
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kCycleSeconds = 15.0;

    // Fall back to a deterministic 60 Hz step clock if caller passes 0 elapsed
    // time on the initial frame.
    const double effectiveSeconds =
        (std::isfinite(elapsedSeconds) && elapsedSeconds > 0.0)
            ? elapsedSeconds
            : static_cast<double>(stepIndex) / 60.0;
    const double phase = std::fmod(std::max(0.0, effectiveSeconds), kCycleSeconds);

    if (phase < 3.0) {
        // Stage 1 [0..3s): Room 01 Walk & Panoramic Look Inspection
        const double u = phase / 3.0;
        input.aimX = static_cast<float>(0.65 * std::sin(u * 2.0 * kPi));
        input.aimY = static_cast<float>(0.22 * std::cos(u * 2.0 * kPi));
        input.moveX = static_cast<float>(0.35 * std::sin(u * 2.0 * kPi));
        input.moveY = 0.0f;
        input.moveZ = (phase < 1.8) ? 0.55f : -0.25f;
        input.swing = false;
        input.autoSwing = false;
        input.block = false;
        input.offHandGuard = (phase >= 2.0);
    } else if (phase < 8.0) {
        // Stage 2 [3..8s): Left/Right Lateral Target Cuts (+/-0.95 m lanes)
        const double stageTime = phase - 3.0;
        const int beatIndex = static_cast<int>(stageTime / 1.25);
        const double beatPhase = std::fmod(stageTime, 1.25) / 1.25;
        const float laneSign = (beatIndex % 2 == 0) ? -1.0f : 1.0f;

        // Sweep across the active lateral target lane during each 1.25s beat.
        const float sweepOffset =
            static_cast<float>(0.28 * std::sin(beatPhase * 2.0 * kPi));
        input.aimX = std::clamp(laneSign * 0.58f + sweepOffset, -1.0f, 1.0f);
        input.aimY = static_cast<float>(0.24 * std::cos(beatPhase * 2.0 * kPi));
        input.moveX = laneSign * 0.25f;
        input.moveY = 0.0f;
        input.moveZ = 0.0f;
        input.swing = (beatPhase >= 0.15 && beatPhase <= 0.78);
        input.autoSwing = true;
        input.block = false;
        input.offHandGuard = (beatIndex % 2 == 1);
    } else if (phase < 12.0) {
        // Stage 3 [8..12s): Centered Vertical Saber Auto-Deflect Barrage (RMB)
        const double stageTime = phase - 8.0;
        input.aimX = static_cast<float>(0.22 * std::sin(stageTime * 1.5 * kPi));
        input.aimY = static_cast<float>(0.14 * std::cos(stageTime * 1.5 * kPi));
        input.moveX = static_cast<float>(0.20 * std::cos(stageTime * kPi));
        input.moveY = 0.0f;
        input.moveZ = (stageTime < 2.2) ? -0.30f : 0.15f;
        input.swing = false;
        input.autoSwing = false;
        input.block = true;  // Holds RMB upright centered auto-deflect stance
        input.offHandGuard = true;
    } else {
        // Stage 4 [12..15s): Mixed Finale & Return to Center
        const double stageTime = phase - 12.0;
        const double u = stageTime / 3.0;
        input.aimX = static_cast<float>(0.48 * std::sin(u * 4.0 * kPi));
        input.aimY = static_cast<float>(0.20 * std::sin(u * 2.0 * kPi));
        input.moveX = static_cast<float>(-0.20 * std::sin(u * 2.0 * kPi));
        input.moveY = 0.0f;
        input.moveZ = -0.20f;
        input.swing = (stageTime < 1.6);
        input.autoSwing = true;
        input.block = (stageTime >= 1.6);
        input.offHandGuard = true;
    }

    return input;
}

// Retain the original sampler entry point for existing v1 callers. New playable
// demo code uses the explicitly named Basic sampler, never this frozen route.
[[nodiscard]] inline DesktopInputState sampleDesktopDemoSequence(
    std::uint32_t stepIndex, double elapsedSeconds) noexcept {
    return sampleDesktopBenchmarkSequence(stepIndex, elapsedSeconds);
}

[[nodiscard]] inline DesktopInputState sampleDesktopBasicDemoSequence(
    std::uint32_t stepIndex, double elapsedSeconds) noexcept {
    DesktopInputState input{};
    constexpr double kCycleSeconds = 15.0;
    // DesktopTrackingSource adds 0.9 rad of ready pitch to 1.2 * aimY.
    // -0.75 therefore levels the blade without thrust or a scripted swing.
    constexpr float kLevelBladeAimY = -0.75f;
    constexpr float kRightLaneAimX = 0.60f;
    constexpr float kLeftLaneAimX = -0.67f;

    // Zero is a valid sequence origin, including when F8 enables the demo
    // after many completed steps. Never substitute step time for that origin.
    const double effectiveSeconds =
        (std::isfinite(elapsedSeconds) && elapsedSeconds >= 0.0)
            ? elapsedSeconds
            : desktopBenchmarkTime(stepIndex);
    const double phase = std::fmod(effectiveSeconds, kCycleSeconds);
    // Keep the support hand raised during the unassisted settle/cut phase;
    // RMB's automatic returns otherwise intercept the guard demonstration.
    input.offHandGuard = phase < 8.0;
    const auto smoothstep = [](double value) noexcept {
        const double u = std::clamp(value, 0.0, 1.0);
        return static_cast<float>(u * u * (3.0 - 2.0 * u));
    };

    if (phase < 3.0) {
        // Settle into the right lane without moving the encounter anchor.
        input.aimX = kRightLaneAimX * smoothstep(phase / 3.0);
        input.aimY = kLevelBladeAimY;
    } else if (phase < 8.0) {
        // Four alternating sweeps with a short hold at each end. Rest reach
        // and level aim follow the successful cursor-only probe. MMB would
        // override this aim with its own randomized pitch/yaw arc.
        const double stageTime = phase - 3.0;
        const int beatIndex = static_cast<int>(stageTime / 1.25);
        const double beatTime = std::fmod(stageTime, 1.25);
        const bool rightToLeft = (beatIndex % 2 == 0);
        const float from = rightToLeft ? kRightLaneAimX : kLeftLaneAimX;
        const float to = rightToLeft ? kLeftLaneAimX : kRightLaneAimX;
        input.aimX = from + (to - from) * smoothstep((beatTime - 0.20) / 0.85);
        input.aimY = kLevelBladeAimY;
    } else if (phase < 12.0) {
        // Explicit desktop assistance and physical off-hand guard are distinct
        // inputs; the existing source/rules still decide their outcomes.
        input.block = true;
        input.offHandGuard = true;
    } else {
        const double stageTime = phase - 12.0;
        const double beatTime = std::fmod(stageTime, 1.0);
        const bool active = stageTime < 2.0;
        // A released interval between pulses creates a new MMB rising edge.
        // Each one-second beat outlasts the source's 0.32–0.48s swing arc.
        input.autoSwing = active && beatTime >= 0.10 && beatTime < 0.25;
        input.swing = active && beatTime >= 0.55 && beatTime < 0.75;
        input.offHandGuard = input.swing;
        // The final second releases all buttons and returns to ready aim.
        input.aimY = kLevelBladeAimY * (1.0f - smoothstep(stageTime - 2.0));
    }

    return input;
}

[[nodiscard]] inline bool hasDesktopDemoOverride(
    const DesktopInputState& liveInput) noexcept {
    return liveInput.swing || liveInput.autoSwing || liveInput.block ||
           liveInput.offHandGuard ||
           std::abs(liveInput.moveX) > 1e-4f ||
           std::abs(liveInput.moveY) > 1e-4f ||
           std::abs(liveInput.moveZ) > 1e-4f;
}

// Allows a live operator to override the automated demo choreography seamlessly
// whenever they press WASD/QE/F or click mouse buttons, while preserving the
// automated sequence when the mouse/keyboard are untouched.
[[nodiscard]] inline DesktopInputState mergeDesktopDemoInput(
    const DesktopInputState& liveInput,
    const DesktopInputState& demoInput) noexcept {
    if (hasDesktopDemoOverride(liveInput)) {
        return liveInput;
    }
    return demoInput;
}

}  // namespace mdojo
