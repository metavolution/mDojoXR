#pragma once

// Stable transport-neutral dojo environment setup.
//
// This is presentation state, not gameplay or recorder truth: atmosphere and
// lights can evolve without changing the tracking/gameplay/persistence layers.

#include <cmath>
#include <limits>

#include "mgfx/Engine.h"
#include "render/DojoVisualProfile.h"

namespace mdojo {

struct DojoEnvironmentPulse {
    float glowPulse = 1.0f;
    float ledPulse = 1.0f;
    mgfx::math::vec4 glowTint{1.0f, 1.0f, 1.0f, 1.0f};
    mgfx::math::vec4 ledTint{1.0f, 1.0f, 1.0f, 1.0f};
};

[[nodiscard]] inline DojoEnvironmentPulse computeDojoEnvironmentPulse(
    float presentationTimeSeconds,
    bool animated,
    bool glowNeeded = true,
    bool ledNeeded = true) noexcept {
    DojoEnvironmentPulse pulse{};
    // Match the procedural phase safety bound before multiplying time.
    if (animated && std::isfinite(presentationTimeSeconds) &&
        std::abs(presentationTimeSeconds) <= std::numeric_limits<float>::max() / 32.0f) {
        if (glowNeeded)
            pulse.glowPulse = 1.0f + 0.35f * std::sin(presentationTimeSeconds * 2.2f);
        if (ledNeeded)
            pulse.ledPulse = 1.0f + 0.28f * std::sin(presentationTimeSeconds * 1.3f + 1.1f);
    }
    pulse.glowTint = mgfx::math::vec4(
        pulse.glowPulse, pulse.glowPulse, pulse.glowPulse, 1.0f);
    pulse.ledTint = mgfx::math::vec4(
        pulse.ledPulse, pulse.ledPulse, pulse.ledPulse, 1.0f);
    return pulse;
}

struct DojoFloorPulse {
    DojoEnvironmentPulse environment{};
    float deckEmissiveScale = 1.0f;
    mgfx::math::vec4 deckTint{1.0f};
};

// Only adopted fused content can consume deck emission. Analytic guides use
// inline colors and cannot accept a generic emissive-scale draw feature; their
// optional six-second breathing cue uses the guide-only tint payload.
[[nodiscard]] inline DojoFloorPulse computeDojoFloorPulse(
    float time, bool animated, bool glowRequested, bool fusedGlowAdopted,
    bool separateGlowAdopted, bool analyticGuideFloor, bool ledAdopted) noexcept {
    const bool pulseDeck = glowRequested && fusedGlowAdopted &&
                           !separateGlowAdopted && !analyticGuideFloor;
    const bool pulseAnalyticFloor = glowRequested && analyticGuideFloor;
    DojoFloorPulse result{};
    result.environment = computeDojoEnvironmentPulse(
        time, animated, pulseDeck || separateGlowAdopted, ledAdopted);
    if (pulseDeck) result.deckEmissiveScale = result.environment.glowPulse;
    if (pulseAnalyticFloor && animated && std::isfinite(time) &&
        std::abs(time) <= std::numeric_limits<float>::max() / 32.0f) {
        // The analytic guide pipeline is opaque and uses draw-tint alpha as a
        // guide-only brightness multiplier. RGB stays neutral so the much
        // larger matte deck does not pulse. Both eyes share this timestamp.
        // This art cue is not a measurement of the player's breathing.
        constexpr float kCycleSeconds = 6.0f;
        constexpr float kRadiansPerCycle = 6.28318530718f;
        const float phase = std::fmod(time, kCycleSeconds) / kCycleSeconds;
        const float tint = 1.0f + 0.05f * std::sin(phase * kRadiansPerCycle);
        result.deckTint = mgfx::math::vec4(1.0f, 1.0f, 1.0f, tint);
    }
    return result;
}

inline void applyDojoEnvironment(mgfx::Engine& engine,
                                 const DojoVisualProfile& profile) {
    engine.setAtmosphere(profile.atmosphere);
    if (profile.accentLights.empty()) {
        engine.setLights(profile.lights);
    } else {
        std::vector<mgfx::pbr::LightDescriptor> combined;
        combined.reserve(profile.lights.size() + profile.accentLights.size());
        combined.insert(combined.end(), profile.lights.begin(), profile.lights.end());
        combined.insert(combined.end(), profile.accentLights.begin(), profile.accentLights.end());
        engine.setLights(combined);
    }
}

}  // namespace mdojo
