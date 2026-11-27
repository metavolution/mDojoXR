#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>

#include "mgfx/procedural2B/surfaces/LivingMaterialCompiler.h"

namespace {
using mgfx::procedural2B::LivingAnimationMode;
using mgfx::procedural2B::LivingPhaseChannel;
using mgfx::procedural2B::surfaces::LivingPresentationState;
using mgfx::procedural2B::surfaces::LivingPresentationControls;
using mgfx::procedural2B::surfaces::LivingPulsePath;
using mgfx::procedural2B::surfaces::evaluateLivingPresentation;

int checks = 0;
int failures = 0;

void require(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        ++failures;
        std::cerr << "[FAIL] " << message << '\n';
    }
}

bool near(float actual, float expected) {
    return std::isfinite(actual) && std::abs(actual - expected) <= 2.0e-6f;
}

void baseline(const LivingPresentationState& state) {
    require(state.emissiveScale == 1.0f && !state.arcLengthPulse,
            "disabled or invalid runtime input must retain the authored baseline");
}

LivingPhaseChannel channel(LivingAnimationMode mode) {
    LivingPhaseChannel c{};
    c.mode = mode;
    c.baseEmissive = {0.25f, 0.5f, 0.125f};
    c.pulseAmplitude = 0.5f;
    c.pulseFrequencyHz = 1.0f;
    c.phaseOffsetRadians = 0.0f;
    c.solitonSpeed = 1.0f;
    c.solitonWidth = 0.125f;
    return c;
}

void testModesAndBaseline() {
    for (auto mode : {LivingAnimationMode::Breathing, LivingAnimationMode::ArcLengthPulse}) {
        auto c = channel(mode);
        baseline(evaluateLivingPresentation(c, 0.25, 1.0f, 1.0f, false));
        baseline(evaluateLivingPresentation(c, 0.25, 1.0f, 0.0f, true));
        baseline(evaluateLivingPresentation(c, 0.25, 1.0f, -1.0f, true));
        c.pulseAmplitude = 0.0f;
        baseline(evaluateLivingPresentation(c, 0.25, 1.0f, 1.0f, true));
    }
    auto breathing = channel(LivingAnimationMode::Breathing);
    // With base=.5 and amplitude=.5, quarter-cycle maxima/minima are 2 and 1.
    for (auto [time, expected] : std::array<std::array<double, 2>, 4>{{
             {{0.0, 1.5}}, {{0.25, 2.0}}, {{0.5, 1.5}}, {{0.75, 1.0}}}}) {
        const auto state = evaluateLivingPresentation(breathing, time, 1.0f, 1.0f, true);
        require(!state.arcLengthPulse && near(state.emissiveScale, static_cast<float>(expected)),
                "breathing must modulate only scalar strength at known phases");
    }
    auto traveling = channel(LivingAnimationMode::ArcLengthPulse);
    for (double time : {0.0, 0.25, 0.5, 0.75}) {
        const auto state = evaluateLivingPresentation(traveling, time, 1.0f, 1.0f, true);
        require(state.emissiveScale == 1.0f && state.arcLengthPulse &&
                    near(state.arcLengthPulse->wavePhase, static_cast<float>(time)),
                "traveling pulse must advance spatially without accidental breathing");
    }
    // Inactive mode parameters must not couple the two animation controls.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    breathing.solitonSpeed = nan;
    breathing.solitonWidth = nan;
    require(near(evaluateLivingPresentation(breathing, 0.25, 1, 1, true).emissiveScale, 2.0f),
            "breathing must ignore unused pulse parameters");
    traveling.pulseFrequencyHz = nan;
    traveling.baseEmissive = {nan, nan, nan};
    const auto pulse = evaluateLivingPresentation(traveling, 0.25, 1, 1, true);
    require(pulse.emissiveScale == 1.0f && pulse.arcLengthPulse &&
                near(pulse.arcLengthPulse->wavePhase, 0.25f),
            "traveling mode must ignore unused breathing parameters");
}

void testControls() {
    auto c = channel(LivingAnimationMode::ArcLengthPulse);
    for (float speed : {-1.0f, 0.0f, 1.0f, 2.0f, 3.0f}) {
        const auto state = evaluateLivingPresentation(c, 0.125, speed, 1.0f, true);
        const float expected = speed <= 0 ? 0.0f : speed >= 2 ? 0.25f : 0.125f;
        require(state.arcLengthPulse && near(state.arcLengthPulse->wavePhase, expected),
                "speed must clamp to [0,2] without inventing another clock");
    }
    for (float intensity : {0.5f, 1.0f, 2.0f, 3.0f}) {
        const auto state = evaluateLivingPresentation(c, 0.25, 1, intensity, true);
        const float expected = intensity >= 2 ? 1.0f : intensity * 0.5f;
        require(state.arcLengthPulse && near(state.arcLengthPulse->pulseAmplitude, expected) &&
                    near(state.arcLengthPulse->wavePhase, 0.25f) && state.emissiveScale == 1.0f,
                "intensity changes pulse amplitude only and clamps to [0,2]");
    }
    for (auto [width, expected] : std::array<std::array<float, 2>, 3>{{
             {{0.01f, 0.04f}}, {{0.125f, 0.125f}}, {{1.0f, 0.45f}}}}) {
        c.solitonWidth = width;
        const auto state = evaluateLivingPresentation(c, 0.0, 1, 1, true);
        require(state.arcLengthPulse && near(state.arcLengthPulse->solitonWidth, expected),
                "pulse width must stay within the shader's admitted interval");
    }
}

void testPreciseClockAndWrap() {
    for (auto mode : {LivingAnimationMode::Breathing, LivingAnimationMode::ArcLengthPulse}) {
        auto c = channel(mode);
        constexpr double largeTime = 16777216.0; // Binary32 spacing is already two seconds.
        require(static_cast<float>(largeTime + 0.25) == static_cast<float>(largeTime + 0.75),
                "precision fixture must collapse if converted to float too early");
        const auto a = evaluateLivingPresentation(c, largeTime + 0.25, 1, 1, true);
        const auto b = evaluateLivingPresentation(c, largeTime + 0.75, 1, 1, true);
        if (mode == LivingAnimationMode::Breathing) {
            require(near(a.emissiveScale, 2.0f) && near(b.emissiveScale, 1.0f),
                    "breathing must retain subsecond phase from binary64 renderer time");
        } else {
            require(a.arcLengthPulse && b.arcLengthPulse &&
                        near(a.arcLengthPulse->wavePhase, 0.25f) &&
                        near(b.arcLengthPulse->wavePhase, 0.75f),
                    "traveling pulse must retain subsecond phase from binary64 renderer time");
        }
        c.phaseOffsetRadians = std::numbers::pi_v<float> / 2.0f;
        const auto offset = evaluateLivingPresentation(c, 0.0, 1, 1, true);
        const auto repeated = evaluateLivingPresentation(c, 1099511627776.0, 1, 1, true);
        if (mode == LivingAnimationMode::Breathing) {
            require(near(offset.emissiveScale, 2.0f) && near(repeated.emissiveScale, 2.0f),
                    "whole periods must preserve the breathing phase offset");
        } else {
            require(offset.arcLengthPulse && repeated.arcLengthPulse &&
                        near(offset.arcLengthPulse->wavePhase, 0.25f) &&
                        near(repeated.arcLengthPulse->wavePhase, 0.25f),
                    "whole periods must preserve the traveling phase offset");
        }
    }
    const auto c = channel(LivingAnimationMode::ArcLengthPulse);
    for (double time : {0.0, 1.0, std::nextafter(1.0, 0.0), -1.0e-20,
                        std::numeric_limits<double>::max()}) {
        const auto state = evaluateLivingPresentation(c, time, 1, 1, true);
        require(state.arcLengthPulse && state.arcLengthPulse->wavePhase >= 0.0f &&
                    state.arcLengthPulse->wavePhase < 1.0f,
                "pulse phase must remain in [0,1) after conversion to shader float");
        if (state.arcLengthPulse) {
            mgfx::DrawFeatures features{};
            features.emissiveScale = state.emissiveScale;
            features.arcLengthPulse = state.arcLengthPulse;
            const auto encoded = mgfx::encodeDrawFeatures(features, mgfx::DrawVertexLayout::Full, false);
            require(std::isfinite(encoded.extraData.x) && encoded.extraData.x >= 0 &&
                        encoded.extraData.x < 1 && std::isfinite(encoded.extraData.z),
                    "evaluator output must remain admissible to existing draw encoding");
        }
    }
}

void testReturningPulse() {
    auto c = channel(LivingAnimationMode::ArcLengthPulse);
    const auto returning = [&](double time, bool enabled = true, float intensity = 1.0f) {
        return evaluateLivingPresentation(c, time, 1, intensity, enabled, LivingPulsePath::PingPong);
    };
    for (auto [time, expected] : std::array<std::array<double, 2>, 6>{{
             {{0, 0}}, {{0.125, 0.1464466094}}, {{0.25, 0.5}},
             {{0.5, 1}}, {{0.75, 0.5}}, {{1, 0}}}}) {
        const auto state = returning(time);
        require(state.emissiveScale == 1 && state.arcLengthPulse &&
                    near(state.arcLengthPulse->wavePhase, static_cast<float>(expected)) &&
                    state.arcLengthPulse->wavePhase < 1 &&
                    state.arcLengthPulse->pulseAmplitude == 0.5f &&
                    state.arcLengthPulse->solitonWidth == 0.125f,
                "returning pulse must ease out and back without altering brightness or width");
    }
    float previous = -1;
    for (unsigned step = 0; step <= 32; ++step) {
        const double time = static_cast<double>(step) / 64;
        const auto outbound = returning(time);
        const auto inbound = returning(1 - time);
        require(outbound.arcLengthPulse && inbound.arcLengthPulse &&
                    outbound.arcLengthPulse->wavePhase >= previous &&
                    near(outbound.arcLengthPulse->wavePhase, inbound.arcLengthPulse->wavePhase),
                "outbound motion must be monotonic and symmetric with the return journey");
        if (outbound.arcLengthPulse) previous = outbound.arcLengthPulse->wavePhase;
    }
    baseline(returning(0.25, false));
    baseline(returning(0.25, true, 0));
    baseline(evaluateLivingPresentation(c, 0.25, 1, 1, true, static_cast<LivingPulsePath>(255)));
    const auto precise = returning(16777216.25);
    require(precise.arcLengthPulse && near(precise.arcLengthPulse->wavePhase, 0.5f),
            "returning pulse must preserve binary64 subsecond timing");
    c.phaseOffsetRadians = std::numbers::pi_v<float> / 2;
    for (double time : {0.0, 1099511627776.0}) {
        const auto state = returning(time);
        require(state.arcLengthPulse && near(state.arcLengthPulse->wavePhase, 0.5f),
                "existing phase offsets must still stagger returning pulses across groups");
    }
    const auto huge = returning(std::numeric_limits<double>::max());
    require(huge.arcLengthPulse && std::isfinite(huge.arcLengthPulse->wavePhase) &&
                huge.arcLengthPulse->wavePhase >= 0 && huge.arcLengthPulse->wavePhase < 1,
            "returning motion must remain finite and shader-admissible at very large times");
    for (double time : {0.0, 0.25, 0.5, 0.75}) {
        const auto legacy = evaluateLivingPresentation(c, time, 1, 1, true);
        const auto loop = evaluateLivingPresentation(c, time, 1, 1, true, LivingPulsePath::Loop);
        require(legacy.emissiveScale == loop.emissiveScale && legacy.arcLengthPulse && loop.arcLengthPulse &&
                    legacy.arcLengthPulse->wavePhase == loop.arcLengthPulse->wavePhase,
                "the old overload must retain exactly the default loop behavior");
    }
    c.mode = LivingAnimationMode::Breathing;
    for (double time : {0.0, 0.25, 0.75}) {
        const auto legacy = evaluateLivingPresentation(c, time, 1, 1, true);
        const auto alternate = returning(time);
        require(legacy.emissiveScale == alternate.emissiveScale && !alternate.arcLengthPulse,
                "pulse path must not retune breathing channels");
    }
}

void testSharedControlAdmission() {
    // Independent truth table: master switch gates both modes; each per-mode
    // switch gates only its own channel. Use known quarter-cycle results.
    for (auto mode : {LivingAnimationMode::Breathing, LivingAnimationMode::ArcLengthPulse}) {
        const auto c = channel(mode);
        for (bool animate : {false, true}) {
            for (bool breathing : {false, true}) {
                for (bool pulse : {false, true}) {
                    for (auto path : {LivingPulsePath::Loop, LivingPulsePath::PingPong}) {
                        const LivingPresentationControls controls{
                            .animate = animate, .breathing = breathing, .pulse = pulse, .pulsePath = path};
                        const auto state = evaluateLivingPresentation(c, 0.25, controls);
                        const bool enabled = animate &&
                            (mode == LivingAnimationMode::Breathing ? breathing : pulse);
                        if (!enabled) baseline(state);
                        else if (mode == LivingAnimationMode::Breathing)
                            require(near(state.emissiveScale, 2) && !state.arcLengthPulse,
                                    "shared controls must independently admit breathing");
                        else
                            require(state.emissiveScale == 1 && state.arcLengthPulse &&
                                        near(state.arcLengthPulse->wavePhase,
                                             path == LivingPulsePath::Loop ? 0.25f : 0.5f),
                                    "shared controls must independently admit the selected pulse path");
                    }
                }
            }
        }
        for (double time : {0.0, 0.125, 16777216.25}) {
            const auto legacy = evaluateLivingPresentation(c, time, 1, 1, true);
            const auto defaults = evaluateLivingPresentation(c, time, LivingPresentationControls{});
            require(legacy.emissiveScale == defaults.emissiveScale &&
                        legacy.arcLengthPulse.has_value() == defaults.arcLengthPulse.has_value() &&
                        (!legacy.arcLengthPulse ||
                         (legacy.arcLengthPulse->wavePhase == defaults.arcLengthPulse->wavePhase &&
                          legacy.arcLengthPulse->pulseAmplitude == defaults.arcLengthPulse->pulseAmplitude &&
                          legacy.arcLengthPulse->solitonWidth == defaults.arcLengthPulse->solitonWidth)),
                    "default host controls must exactly preserve the existing overload");
        }
        const LivingPresentationControls faster{.speed = 2, .intensity = 1.5f};
        const auto state = evaluateLivingPresentation(c, 0.125, faster);
        if (mode == LivingAnimationMode::Breathing)
            require(near(state.emissiveScale, 2.5f), "shared controls must forward breathing speed/intensity");
        else
            require(state.arcLengthPulse && near(state.arcLengthPulse->wavePhase, 0.25f) &&
                        near(state.arcLengthPulse->pulseAmplitude, 0.75f),
                    "shared controls must forward pulse speed/intensity");
    }
    auto invalid = channel(static_cast<LivingAnimationMode>(255));
    baseline(evaluateLivingPresentation(invalid, 0.25, LivingPresentationControls{}));
}

void testInvalidInputsAndFiniteLimits() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    for (auto mode : {LivingAnimationMode::Breathing, LivingAnimationMode::ArcLengthPulse}) {
        const auto c = channel(mode);
        for (float value : {nan, inf, -inf}) {
            baseline(evaluateLivingPresentation(c, value, 1, 1, true));
            baseline(evaluateLivingPresentation(c, 0.25, value, 1, true));
            baseline(evaluateLivingPresentation(c, 0.25, 1, value, true));
            for (auto member : {&LivingPhaseChannel::pulseAmplitude,
                                &LivingPhaseChannel::phaseOffsetRadians}) {
                auto bad = c;
                bad.*member = value;
                baseline(evaluateLivingPresentation(bad, 0.25, 1, 1, true));
            }
            auto bad = c;
            if (mode == LivingAnimationMode::Breathing) bad.pulseFrequencyHz = value;
            else bad.solitonSpeed = value;
            baseline(evaluateLivingPresentation(bad, 0.25, 1, 1, true));
            if (mode == LivingAnimationMode::Breathing) {
                for (unsigned component = 0; component < 3; ++component) {
                    bad = c;
                    bad.baseEmissive[component] = value;
                    baseline(evaluateLivingPresentation(bad, 0.25, 1, 1, true));
                }
            } else {
                bad = c;
                bad.solitonWidth = value;
                baseline(evaluateLivingPresentation(bad, 0.25, 1, 1, true));
            }
        }
        auto negative = c;
        negative.pulseAmplitude = -0.5f;
        baseline(evaluateLivingPresentation(negative, 0.25, 1, 1, true));
        auto extreme = c;
        extreme.pulseAmplitude = std::numeric_limits<float>::max();
        extreme.baseEmissive = mgfx::math::vec3(std::numeric_limits<float>::min());
        const auto state = evaluateLivingPresentation(extreme, 0.25, 1, 2, true);
        require(std::isfinite(state.emissiveScale) && state.emissiveScale >= 1,
                "large finite amplitude must not overflow scalar emission");
        require(!state.arcLengthPulse || std::isfinite(state.arcLengthPulse->pulseAmplitude),
                "large finite amplitude must not overflow pulse emission");
    }
    auto invalidMode = channel(static_cast<LivingAnimationMode>(255));
    baseline(evaluateLivingPresentation(invalidMode, 0.25, 1, 1, true));
}
} // namespace

int main() {
    testModesAndBaseline();
    testControls();
    testPreciseClockAndWrap();
    testReturningPulse();
    testSharedControlAdmission();
    testInvalidInputsAndFiniteLimits();
    std::cout << "Living presentation: " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
