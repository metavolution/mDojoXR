#pragma once

#include "mgfx/PostProcessConfig.h"

#include <cmath>
#include <cstdint>
#include <optional>

namespace mgfx {

// Sampling must be selected before collection: Drawable exposes the exact
// raster matrices to application code. Jittered is a promise that this frame's
// main scene uses supported temporal content. Engine validates that promise
// after collection and rejects an unsupported frame before graph recording.
enum class TemporalSampling : std::uint8_t {
    Unjittered,
    Jittered,
};

// Resource-free observation values for one presentation family. Empty fields
// inherit the configured baseline; an explicit zero remains a real override.
// Resource formats, quality/capability flags and scientific state stay outside
// this contract. Engine resolves it once before invoking draw callbacks.
struct PostProcessFrameIntent {
    std::optional<float> volumetricStrength;
    std::optional<float> volumetricDistanceDensity;
    std::optional<float> volumetricInScatterStrength;
    std::optional<math::vec4> volumetricTint;
    std::optional<float> vignetteStrength;
    std::optional<float> halationThreshold;
    std::optional<float> halationStrength;
    // Safe for arbitrary content, including frames which bypass TAA. An owned
    // TAA pass may still filter supported unjittered content. Select Jittered
    // explicitly for temporal subpixel antialiasing; this requires TAA ownership.
    TemporalSampling temporalSampling = TemporalSampling::Unjittered;
    // Preview: 0 none, 1 protanopia, 2 deuteranopia, 3 tritanopia. The generation
    // must already own the effect; quality retains implementation selection.
    std::optional<int> colorBlindnessType{};
    std::optional<float> colorBlindnessStrength{};
    // Empty inherits the baseline; zero explicitly selects neutral compensation.
    std::optional<float> exposureCompensationEV{};
    // Optional scene-linear auto-exposure target. A finite positive value is
    // required; the GPU packer applies its supported range.
    std::optional<float> autoExposureTargetLuminance{};
    // Resource-free override for an effect already owned by the construction
    // recipe. Empty inherits the baseline; zero explicitly selects neutral.
    std::optional<float> colorInvertStrength{};

    // Preserve authored float ranges; reject nonfinite values and unknown types.
    [[nodiscard]] bool valid() const noexcept {
        const auto finite = [](const std::optional<float>& value) {
            return !value || std::isfinite(*value);
        };
        return (temporalSampling == TemporalSampling::Unjittered ||
                temporalSampling == TemporalSampling::Jittered)
            && finite(volumetricStrength) && finite(volumetricDistanceDensity)
            && finite(volumetricInScatterStrength) && finite(vignetteStrength)
            && finite(halationThreshold) && finite(halationStrength)
            && (!colorBlindnessType || (*colorBlindnessType >= 0 && *colorBlindnessType <= 3))
            && finite(colorBlindnessStrength) && finite(exposureCompensationEV)
            && finite(colorInvertStrength)
            && (!autoExposureTargetLuminance ||
                (std::isfinite(*autoExposureTargetLuminance) && *autoExposureTargetLuminance > 0.0f))
            && (!volumetricTint || (std::isfinite(volumetricTint->x)
                && std::isfinite(volumetricTint->y) && std::isfinite(volumetricTint->z)
                && std::isfinite(volumetricTint->w)));
    }

    [[nodiscard]] PostProcessConfig resolve(const PostProcessConfig& baseline) const noexcept {
        auto post = baseline;
        post.volumetricStrength = volumetricStrength.value_or(baseline.volumetricStrength);
        post.volumetricDistanceDensity = volumetricDistanceDensity.value_or(
            baseline.volumetricDistanceDensity);
        post.volumetricInScatterStrength = volumetricInScatterStrength.value_or(
            baseline.volumetricInScatterStrength);
        post.volumetricTint = volumetricTint.value_or(baseline.volumetricTint);
        post.vignetteStrength = vignetteStrength.value_or(baseline.vignetteStrength);
        post.halationThreshold = halationThreshold.value_or(baseline.halationThreshold);
        post.halationStrength = halationStrength.value_or(baseline.halationStrength);
        post.colorBlindnessType = colorBlindnessType.value_or(baseline.colorBlindnessType);
        post.colorBlindnessStrength = colorBlindnessStrength.value_or(baseline.colorBlindnessStrength);
        post.exposureCompensationEV = exposureCompensationEV.value_or(baseline.exposureCompensationEV);
        post.autoExposureTargetLuminance = autoExposureTargetLuminance.value_or(
            baseline.autoExposureTargetLuminance);
        post.colorInvertStrength = colorInvertStrength.value_or(baseline.colorInvertStrength);
        return post;
    }
};

} // namespace mgfx
