#pragma once

#include <cstdint>

namespace mgfx {

// Meaning of the completed-opaque observation bound to the water depth input.
// This is distinct from early HZB MAX and any post surface-depth policy.
enum class OpaqueDepthEncoding : std::uint32_t {
    Scalar = 0,
    SampleInterval = 1,
};

// Construction-owned policy. The reference mode copies the complete opaque
// scene at mip zero; it does not make filtered higher mips depth-certified.
enum class OpaqueSceneCaptureMode : std::uint8_t {
    HalfResolutionPyramid,
    FullResolutionReference,
};

struct OpaqueSceneCaptureLayout {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t mipLevels = 0;

    [[nodiscard]] constexpr bool valid() const noexcept {
        return width > 0 && height > 0 && mipLevels > 0;
    }
};

// The bounded mip family is shared with generic translucent consumers. Their
// filtered mip samples do not have the water receiver's point-fetch guarantee.
inline constexpr std::uint32_t kOpaqueSceneMaxMips = 3;

[[nodiscard]] constexpr OpaqueSceneCaptureLayout resolveOpaqueSceneCaptureLayout(
        OpaqueSceneCaptureMode mode, std::uint32_t width, std::uint32_t height) noexcept {
    if (width == 0 || height == 0) return {};
    switch (mode) {
    case OpaqueSceneCaptureMode::HalfResolutionPyramid:
        width = width > 1 ? width / 2 : 1;
        height = height > 1 ? height / 2 : 1;
        break;
    case OpaqueSceneCaptureMode::FullResolutionReference:
        break;
    default:
        return {};
    }
    OpaqueSceneCaptureLayout result{width, height, 1};
    while (result.mipLevels < kOpaqueSceneMaxMips && (width > 1 || height > 1)) {
        width = width > 1 ? width / 2 : 1;
        height = height > 1 ? height / 2 : 1;
        ++result.mipLevels;
    }
    return result;
}

} // namespace mgfx
