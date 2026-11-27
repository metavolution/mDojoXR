#pragma once

// ============================================================================
// ProceduralDynamicController.h — Zero-Allocation Dynamic Element Controller
// ----------------------------------------------------------------------------
// Evaluates continuous, transport-neutral temporal envelopes for the Procedural
// Spaceship Temple / Meditation Zen Dojo & Bio-Sanctuary environment:
//
//   1. Asymmetric Pranayama Meditation Breathing Envelope (T = 6.0 s):
//        - Inhale & Resonant Hold (tau in [0, 4.0 s)):
//            psi(tau) = 0.5 - 0.5 * cos(pi * (tau / 4.0)^0.85)
//        - Tranquil Exhale (tau in [4.0, 6.0 s)):
//            psi(tau) = 0.5 + 0.5 * cos(pi * ((tau - 4.0) / 2.0))
//      Modulates luminaire emissive scale, crystal/geode bioluminescence, and
//      subtle chromatic warmth without rebuilding GPU buffers.
//
//   2. Diamagnetic Zen Monolith Harmonic Kinematics:
//        - Vertical levitation bobbing: dy(t) = A * sin(omega_y * t)
//        - Slow axial precession yaw  : dtheta(t) = omega_yaw * t
// ============================================================================

#include <algorithm>
#include <cmath>
#include <limits>

#include "mgfx/math/Types.h"
#include "render/procedural/ProceduralDojoConfig.h"

namespace mdojo::procedural {

// Presentation-only controls are committed together after room adoption.
// No tracking, gameplay, or session time is owned by this value.
struct ProceduralDynamicSettings {
    bool enabled = false;
    bool chroma = true;
    float intensity = 1.0f;
    float periodSeconds = 6.0f;
    float phaseOffset = 0.0f;
    float inhaleFraction = 2.0f / 3.0f;
    float holdFraction = 0.0f;
    float sanctuaryLagFraction = 1.0f / 6.0f;
    bool sanctuaryRipple = true;
    ProceduralPerformanceTier tier = ProceduralPerformanceTier::Med;
};

[[nodiscard]] inline ProceduralDynamicSettings makeProceduralDynamicSettings(
    const ProceduralDojoConfig& config, ProceduralPerformanceTier tier) noexcept {
    return {.enabled = config.enableDynamicElements,
            .chroma = config.enableDynamicChroma,
            .intensity = config.animationIntensity,
            .periodSeconds = config.breathingPeriodSeconds,
            .phaseOffset = config.breathingPhaseOffset,
            .inhaleFraction = config.breathingInhaleFraction,
            .holdFraction = config.breathingHoldFraction,
            .sanctuaryLagFraction = config.sanctuaryLagFraction,
            .sanctuaryRipple = config.enableSanctuaryRipple,
            .tier = tier};
}

struct ProceduralDynamicFrameState {
    // Normalized [0, 1] Pranayama meditation breathing phase.
    float breathingEnvelope = 0.5f;

    // Scalar emissive multiplier applied to procedural room & decoration batches
    // when dynamic breathing is active. Equals 1.0f when static.
    float emissiveScale = 1.0f;

    // Subtle harmonic tint multiplier for procedural luminaires / LED guides.
    mgfx::math::vec4 luminaireTint{1.0f, 1.0f, 1.0f, 1.0f};

    // Diamagnetic levitation vertical offset (meters) for alcove monoliths.
    float monolithHoverOffsetY = 0.0f;

    // Slow axial precession angle (radians) for alcove monoliths.
    float monolithYawRadians = 0.0f;

    // Bio-foliage micro-breeze sway phase (radians).
    float foliageSwayPhase = 0.0f;

    // ── Option 2: Sanctuary Counter-Harmonic (Tsukubai Liquid-Plasma & Tōrō Lantern Coupling) ──
    // Normalized [0, 1] counter-envelope, delayed by the configured cycle fraction.
    // Rises as overhead luminaires exhale, creating a calm call-and-response pulse
    // between architectural ceiling luminaires and floor/alcove sanctuary features.
    float sanctuaryCounterPhase = 0.5f;

    // Scalar emissive multiplier for procedural sanctuary decorations (Tsukubai
    // liquid-plasma mirrors, Tōrō cyber-shrine lanterns, crystals, and glow-botany),
    // combining the quadrature counter-harmonic with a 2.4 Hz capillary ripple.
    float sanctuaryEmissiveScale = 1.0f;

    // Harmonic chromatic tint for sanctuary decorations (jade-cyan / warm amber).
    mgfx::math::vec4 sanctuaryTint{1.0f, 1.0f, 1.0f, 1.0f};

    // High-frequency (2.4 Hz) capillary ripple phase (radians) driven by the
    // Kakehi bamboo spillway droplet cadence into the Tsukubai basin.
    float tsukubaiRipplePhase = 0.0f;

    // Subtle pendulum sway angle (radians) for suspended Tōrō shrine lanterns.
    float toroLanternSwayRadians = 0.0f;
};

namespace detail {
// tau is a wrapped position on the canonical six-second cycle. The sanctuary
// uses the same curve inverted and delayed, not a second breathing policy.
[[nodiscard]] inline float breathingEnvelope(float tau, bool inverted,
                                              float inhaleFraction,
                                              float holdFraction) noexcept {
    constexpr float kPi = 3.14159265358979323846f;
    // Keep the original arithmetic for the default 4s/2s cycle.
    const bool original = inhaleFraction == 2.0f / 3.0f;
    const float inhaleEnd = original ? 4.0f : 6.0f * inhaleFraction;
    if (tau < inhaleEnd) {
        const float u = std::clamp(original ? tau * 0.25f : tau / inhaleEnd, 0.0f, 1.0f);
        const float halfCosine = 0.5f * std::cos(kPi * std::pow(u, 0.85f));
        return inverted ? 0.5f + halfCosine : 0.5f - halfCosine;
    }
    // The hold is a fraction of the remaining interval, guaranteeing a
    // positive exhale at every admitted inhale/hold setting.
    const float holdEnd = inhaleEnd + (6.0f - inhaleEnd) * holdFraction;
    if (holdFraction > 0.0f && tau < holdEnd) return inverted ? 0.0f : 1.0f;
    const float v = std::clamp(holdFraction == 0.0f && original ? (tau - 4.0f) * 0.5f
                                      : (tau - holdEnd) / (6.0f - holdEnd), 0.0f, 1.0f);
    const float halfCosine = 0.5f * std::cos(kPi * v);
    return inverted ? 0.5f - halfCosine : 0.5f + halfCosine;
}
} // namespace detail

[[nodiscard]] inline ProceduralDynamicFrameState evaluateProceduralDynamicFrame(
    float presentationTimeSeconds,
    bool animated,
    float animationIntensity = 1.0f,
    ProceduralPerformanceTier tier = ProceduralPerformanceTier::Med,
    bool includeKinematics = true,
    bool includeSanctuary = true,
    float breathingPeriodSeconds = 6.0f,
    bool includeChroma = true,
    float breathingPhaseOffset = 0.0f,
    float breathingInhaleFraction = 2.0f / 3.0f,
    bool includeSanctuaryRipple = true,
    float breathingHoldFraction = 0.0f,
    float sanctuaryLagFraction = 1.0f / 6.0f) noexcept {
    ProceduralDynamicFrameState state{};
    // The largest phase multiplier is below 32, including the ripple harmonic.
    // Reject times that could overflow before reaching sin/cos.
    if (!animated || !std::isfinite(presentationTimeSeconds) ||
        !std::isfinite(animationIntensity) ||
        std::abs(presentationTimeSeconds) > std::numeric_limits<float>::max() / 32.0f) {
        return state;
    }

    const float intensity = std::clamp(animationIntensity, 0.0f, 2.0f);
    if (intensity <= 1.0e-4f) {
        return state;
    }

    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kBreathPeriod = 6.0f; // 4.0s inhale/hold + 2.0s exhale
    const float period = std::isfinite(breathingPeriodSeconds)
        ? std::clamp(breathingPeriodSeconds, 4.0f, 12.0f) : kBreathPeriod;
    // Reduce before scaling so long-running sessions do not lose the cycle
    // phase to float multiplication. Ripple and motion retain their cadence.
    float cycleTime = std::fmod(presentationTimeSeconds, period);
    if (cycleTime < 0.0f) cycleTime += period;
    float tau = period == kBreathPeriod
        ? cycleTime : cycleTime * (kBreathPeriod / period);
    // Offset only the visual breath cycle; independent ripples and motion stay
    // on presentation time. Zero preserves the previous calculation exactly.
    const float offset = std::isfinite(breathingPhaseOffset)
        ? std::clamp(breathingPhaseOffset, 0.0f, 1.0f) : 0.0f;
    if (offset > 0.0f && offset < 1.0f) {
        tau += offset * kBreathPeriod;
        if (tau >= kBreathPeriod) tau -= kBreathPeriod;
    }

    const float inhaleFraction = std::isfinite(breathingInhaleFraction)
        ? std::clamp(breathingInhaleFraction, 0.25f, 0.75f) : 2.0f / 3.0f;
    const float holdFraction = std::isfinite(breathingHoldFraction)
        ? std::clamp(breathingHoldFraction, 0.0f, 0.5f) : 0.0f;
    const float breath01 = detail::breathingEnvelope(tau, false, inhaleFraction, holdFraction);

    state.breathingEnvelope = breath01;
    const float signedBreath = 2.0f * breath01 - 1.0f; // [-1, +1]

    // Modulate emissive radiance smoothly around 1.0 so peak inhalation glows
    // warmly and exhalation settles into calm sanctuary ambient light.
    const float tierAmplitudeScale =
        (tier == ProceduralPerformanceTier::Low) ? 0.16f :
        (tier == ProceduralPerformanceTier::Med) ? 0.24f : 0.30f;
    state.emissiveScale = std::max(0.25f, 1.0f + tierAmplitudeScale * intensity * signedBreath);

    // Subtle harmonic chromatic shift between tranquil cyan-jade (exhale) and
    // warm bioluminescent gold-cyan (inhale crest).
    if (includeChroma) {
        const float rMod = 1.0f + 0.08f * intensity * signedBreath;
        const float gMod = 1.0f + 0.11f * intensity * signedBreath;
        const float bMod = 1.0f + 0.06f * intensity * std::cos(presentationTimeSeconds * 1.05f);
        state.luminaireTint = mgfx::math::vec4(rMod, gMod, bMod, 1.0f);
    }

    // The current renderer consumes only tint and emission. Retain motion
    // values for explicit callers without evaluating unused motion every frame.
    if (includeKinematics) {
        state.monolithHoverOffsetY =
            0.035f * intensity * std::sin(presentationTimeSeconds * 1.45f);
        state.monolithYawRadians =
            0.22f * intensity * presentationTimeSeconds;
        state.foliageSwayPhase = presentationTimeSeconds * 1.65f;
    }

    // Sanctuary fields are consumed only when sanctuary decorations exist.
    // Omitted fields retain their neutral defaults; room animation is unchanged.
    if (!includeSanctuary) return state;

    // ── Sanctuary Counter-Harmonic: Tsukubai Liquid-Plasma & Tōrō Lantern Coupling ──
    // Phase-lagged counter-envelope (one sixth of the cycle by default)
    // inverted so sanctuary water basins, lanterns, and crystals swell gently
    // during exhalation while overhead luminaires soften.
    const float lag = std::isfinite(sanctuaryLagFraction)
        ? std::clamp(sanctuaryLagFraction, 0.0f, 1.0f) : 1.0f / 6.0f;
    // A whole cycle is the same phase as zero. Canonicalize it before
    // subtraction so rounding cannot make equivalent settings diverge.
    // Preserve the original default arithmetic and its output exactly.
    const float lagSeconds = lag == 1.0f ? 0.0f
        : lag == 1.0f / 6.0f ? 1.0f : lag * kBreathPeriod;
    float tauLag = tau - lagSeconds;
    if (tauLag < 0.0f) tauLag += kBreathPeriod;
    const float counter01 = detail::breathingEnvelope(tauLag, true, inhaleFraction, holdFraction);
    state.sanctuaryCounterPhase = counter01;
    const float signedCounter = 2.0f * counter01 - 1.0f; // [-1, +1]

    // 2.4 Hz Kakehi bamboo spillway capillary ripple modulation (disabled on Low tier
    // for a calmer minimal envelope, active on Med/High tiers).
    state.tsukubaiRipplePhase = presentationTimeSeconds * (2.0f * kPi * 2.4f);
    const float capillaryRipple =
        (tier == ProceduralPerformanceTier::Low || !includeSanctuaryRipple)
            ? 0.0f
            : (0.045f * std::sin(state.tsukubaiRipplePhase) +
               0.020f * std::cos(state.tsukubaiRipplePhase * 1.618034f));

    state.sanctuaryEmissiveScale = std::max(
        0.30f,
        1.0f + intensity * (0.85f * tierAmplitudeScale * signedCounter + capillaryRipple));

    // Sanctuary chromatic shift: tranquil liquid-plasma cyan-jade during exhalation
    // paired with warm Tōrō paper-core amber harmonic shimmer.
    if (includeChroma) {
        const float sR = 1.0f + intensity * (0.06f * signedCounter + 0.025f * std::sin(presentationTimeSeconds * 2.1f));
        const float sG = 1.0f + intensity * (0.12f * signedCounter + 0.5f * capillaryRipple);
        const float sB = 1.0f + intensity * (0.14f * signedCounter + 0.8f * capillaryRipple);
        state.sanctuaryTint = mgfx::math::vec4(sR, sG, sB, 1.0f);
    }

    if (includeKinematics) {
        state.toroLanternSwayRadians =
            0.018f * intensity * std::sin(presentationTimeSeconds * 1.15f + 0.65f);
    }

    return state;
}

// The room renderer consumes only tint and emission, never kinematics.
[[nodiscard]] inline ProceduralDynamicFrameState evaluateProceduralPresentationFrame(
    float presentationTimeSeconds, bool visualAnimated,
    const ProceduralDynamicSettings& settings, bool includeSanctuary) noexcept {
    return evaluateProceduralDynamicFrame(
        presentationTimeSeconds, visualAnimated && settings.enabled,
        settings.intensity, settings.tier, false, includeSanctuary,
        settings.periodSeconds, settings.chroma, settings.phaseOffset, settings.inhaleFraction,
        settings.sanctuaryRipple, settings.holdFraction, settings.sanctuaryLagFraction);
}

} // namespace mdojo::procedural
