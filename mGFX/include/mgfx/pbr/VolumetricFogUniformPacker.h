#pragma once

// VolumetricFogUniformPacker.h — Pure, NaN-safe workgroup dispatch and
// exponential froxel Z-slice depth helpers for VolumetricFogPass.
//
// Architectural Contract:
//   - Zero Vulkan device/handle dependencies; directly unit-testable on the CPU.
//   - Mirrors the 160x90x64 froxel grid and exponential slice depth mapping
//     (`zNear * pow(zFar / zNear, z / float(gridDepth))`) in
//     `volumetric_fog_inject.comp` and `volumetric_fog_accum.comp`.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mgfx::pbr {

inline constexpr std::uint32_t kVolumetricFogGridWidth  = 160u;
inline constexpr std::uint32_t kVolumetricFogGridHeight = 90u;
inline constexpr std::uint32_t kVolumetricFogGridDepth  = 64u;
inline constexpr float         kVolumetricFogDefaultZNear = 0.05f;
inline constexpr float         kVolumetricFogDefaultZFar  = 200.0f;

struct VolumetricFogWorkgroups {
    std::uint32_t groupCountX = 0u;
    std::uint32_t groupCountY = 0u;
    std::uint32_t groupCountZ = 0u;
};

[[nodiscard]] constexpr VolumetricFogWorkgroups computeVolumetricFogInjectGroups(
    std::uint32_t width = kVolumetricFogGridWidth,
    std::uint32_t height = kVolumetricFogGridHeight,
    std::uint32_t depth = kVolumetricFogGridDepth) noexcept {
    if (width == 0u || height == 0u || depth == 0u) {
        return {};
    }
    return VolumetricFogWorkgroups{
        .groupCountX = (width + 3u) / 4u,
        .groupCountY = (height + 3u) / 4u,
        .groupCountZ = (depth + 3u) / 4u,
    };
}

[[nodiscard]] constexpr VolumetricFogWorkgroups computeVolumetricFogAccumGroups(
    std::uint32_t width = kVolumetricFogGridWidth,
    std::uint32_t height = kVolumetricFogGridHeight) noexcept {
    if (width == 0u || height == 0u) {
        return {};
    }
    return VolumetricFogWorkgroups{
        .groupCountX = (width + 7u) / 8u,
        .groupCountY = (height + 7u) / 8u,
        .groupCountZ = 1u,
    };
}

[[nodiscard]] inline float computeFroxelSliceDepth(
    float zSlice,
    std::uint32_t gridDepth = kVolumetricFogGridDepth,
    float zNear = kVolumetricFogDefaultZNear,
    float zFar = kVolumetricFogDefaultZFar) noexcept {
    const float safeNear = (std::isfinite(zNear) && zNear > 1e-4f)
        ? zNear
        : kVolumetricFogDefaultZNear;
    const float safeFar = (std::isfinite(zFar) && zFar > safeNear + 1e-3f)
        ? zFar
        : kVolumetricFogDefaultZFar;
    const float safeDepth = static_cast<float>(std::max<std::uint32_t>(1u, gridDepth));
    const float safeSlice = std::isfinite(zSlice)
        ? std::clamp(zSlice, 0.0f, safeDepth)
        : 0.0f;
    const float d = safeNear * std::pow(safeFar / safeNear, safeSlice / safeDepth);
    return std::isfinite(d) ? d : safeNear;
}

[[nodiscard]] inline float computeFroxelSliceDepthRatio(
    std::uint32_t gridDepth = kVolumetricFogGridDepth,
    float zNear = kVolumetricFogDefaultZNear,
    float zFar = kVolumetricFogDefaultZFar) noexcept {
    const float safeNear = (std::isfinite(zNear) && zNear > 1e-4f)
        ? zNear
        : kVolumetricFogDefaultZNear;
    const float safeFar = (std::isfinite(zFar) && zFar > safeNear + 1e-3f)
        ? zFar
        : kVolumetricFogDefaultZFar;
    const float safeDepth = static_cast<float>(std::max<std::uint32_t>(1u, gridDepth));
    const float r = std::pow(safeFar / safeNear, 1.0f / safeDepth);
    return (std::isfinite(r) && r > 1.0f) ? r : 1.0f;
}

// Exact constant-cell integration of exp(-sigma * s) over s in [0, stepSize],
// mirroring volumetric_fog_accum.comp with a 2nd-order Taylor series below
// opticalDepth < 1e-3f to avoid subtractive cancellation as sigma -> 0.
[[nodiscard]] inline float computeFroxelCellIntegral(
    float sigma,
    float stepSize) noexcept {
    const float safeSigma = (std::isfinite(sigma) && sigma > 0.0f) ? sigma : 0.0f;
    const float safeStep = (std::isfinite(stepSize) && stepSize > 0.0f) ? stepSize : 0.0f;
    const float opticalDepth = safeSigma * safeStep;
    if (!std::isfinite(opticalDepth)) {
        return 0.0f;
    }
    if (opticalDepth < 1e-3f) {
        return safeStep * (1.0f - 0.5f * opticalDepth + opticalDepth * opticalDepth / 6.0f);
    }
    const float transmittance = std::exp(-opticalDepth);
    const float integral = (1.0f - transmittance) / safeSigma;
    return std::isfinite(integral) ? integral : 0.0f;
}

}  // namespace mgfx::pbr
