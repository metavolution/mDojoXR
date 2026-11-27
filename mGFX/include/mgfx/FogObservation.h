#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mgfx {

// Renderer observation values, independent of resources and domain simulation.
// Numeric modes are mirrored by post.frag's settings.fogMode.
enum class FogMode : std::int32_t { Disabled = 0, Analytical = 1, Froxel = 2 };

// Eight-byte push ABI mirrored by volumetric_fog_inject.comp. The froxel
// integration band stays 0.1..100; light-cluster selection uses the view range.
struct FogClusterDomain {
    float zNear = 0.1f;
    float zFar = 1000.0f;

    [[nodiscard]] bool valid() const noexcept {
        return std::isfinite(zNear) && std::isfinite(zFar) &&
               zNear > 0.0f && zFar > zNear;
    }
};
static_assert(sizeof(FogClusterDomain) == 8);

// Authored controls shared by analytical observation and froxel production.
// Resolve once before upload so graph demand and shader branching agree.
struct FogScatteringControls {
    float noiseAmplitude = 0.0f;
    float phaseG = 0.0f;
    float inScatterStrength = 0.0f;
};

[[nodiscard]] inline FogScatteringControls resolveFogScatteringControls(
    FogScatteringControls controls) noexcept {
    controls.noiseAmplitude = std::isfinite(controls.noiseAmplitude)
        ? std::clamp(controls.noiseAmplitude, 0.0f, 1.0f) : 0.0f;
    controls.phaseG = std::isfinite(controls.phaseG)
        ? std::clamp(controls.phaseG, -0.99f, 0.99f) : 0.0f;
    controls.inScatterStrength = std::isfinite(controls.inScatterStrength)
        ? std::clamp(controls.inScatterStrength, 0.0f, 1.0f) : 0.0f;
    return controls;
}

struct FogObservationPlan {
    FogMode requested = FogMode::Disabled;
    FogMode effective = FogMode::Disabled;
    float strength = 0.0f;
    FogScatteringControls scattering{};

    [[nodiscard]] bool needsFroxel() const noexcept {
        return effective == FogMode::Froxel && strength > 0.0f;
    }

    [[nodiscard]] bool needsLightScattering() const noexcept {
        return needsFroxel() && scattering.inScatterStrength > 0.0f;
    }
};

[[nodiscard]] inline FogObservationPlan resolveFogObservation(
    bool analyticalRequested, bool froxelRequested, float strength,
    float distanceDensity, bool froxelAvailable,
    FogScatteringControls scattering = {}) noexcept {
    FogObservationPlan plan{};
    plan.scattering = resolveFogScatteringControls(scattering);
    plan.requested = froxelRequested ? FogMode::Froxel
        : analyticalRequested ? FogMode::Analytical : FogMode::Disabled;
    if (plan.requested == FogMode::Disabled ||
        !std::isfinite(strength) || strength <= 0.0f ||
        !std::isfinite(distanceDensity) || distanceDensity <= 0.0f) return plan;
    plan.strength = strength < 1.0f ? strength : 1.0f;
    plan.effective = plan.requested == FogMode::Froxel && !froxelAvailable
        ? FogMode::Analytical : plan.requested;
    return plan;
}

// A scheduled graph candidate is never a completed-submission receipt. Reused
// native slots alone cannot identify which frame/view produced their contents.
struct FogVolumeIdentity {
    std::uint32_t frameIndex = 0;
    std::uint32_t viewSlot = 0;
    std::uint64_t targetGeneration = 0;
    std::uint64_t renderSequence = 0;

    [[nodiscard]] constexpr bool matches(const FogVolumeIdentity& other) const noexcept {
        return targetGeneration != 0 && renderSequence != 0 &&
            frameIndex == other.frameIndex && viewSlot == other.viewSlot &&
            targetGeneration == other.targetGeneration && renderSequence == other.renderSequence;
    }
};

} // namespace mgfx
