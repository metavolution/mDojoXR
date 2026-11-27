#pragma once
//
// mgfx/pbr/HZBUniformPacker.h — Pure, NaN-safe Hi-Z Depth Pyramid Mip & Dispatch Packer
//
// Architectural Contract:
//   - Zero Vulkan device/handle dependencies; directly unit-testable on the CPU.
//   - Computes exact mip dimensions, mip counts, 16x16 workgroup counts, and
//     finite `1.0f / vec2(w, h)` push constants for `shaders/hzb_reduce.comp`.

#include "mgfx/math/Types.h"

#include <algorithm>
#include <bit>
#include <cstdint>

namespace mgfx::pbr {

inline constexpr std::uint32_t kHZBWorkgroupSize = 16u;

struct HZBReducePushConstants {
    math::vec2 invOutResolution{1.0f, 1.0f};
};
static_assert(sizeof(HZBReducePushConstants) == 8,
              "HZBReducePushConstants must match hzb_reduce.comp push-constant layout");

struct HZBMipDispatchPlan {
    HZBReducePushConstants constants{};
    std::uint32_t width = 1u;
    std::uint32_t height = 1u;
    std::uint32_t groupsX = 1u;
    std::uint32_t groupsY = 1u;
};

[[nodiscard]] inline constexpr std::uint32_t computeHZBMipDimension(
    std::uint32_t base, std::uint32_t mip) noexcept {
    if (base <= 1u) return 1u;
    const std::uint32_t clampedMip = std::min<std::uint32_t>(mip, 31u);
    return std::max<std::uint32_t>(base >> clampedMip, 1u);
}

[[nodiscard]] inline constexpr std::uint32_t computeHZBMipCount(
    std::uint32_t width, std::uint32_t height) noexcept {
    const std::uint32_t maxDim = std::max({1u, width, height});
    return static_cast<std::uint32_t>(std::bit_width(maxDim));
}

[[nodiscard]] inline constexpr HZBMipDispatchPlan computeHZBMipDispatch(
    std::uint32_t baseWidth, std::uint32_t baseHeight, std::uint32_t mip) noexcept {
    const std::uint32_t w = computeHZBMipDimension(std::max(1u, baseWidth), mip);
    const std::uint32_t h = computeHZBMipDimension(std::max(1u, baseHeight), mip);
    const std::uint32_t gx = (w + kHZBWorkgroupSize - 1u) / kHZBWorkgroupSize;
    const std::uint32_t gy = (h + kHZBWorkgroupSize - 1u) / kHZBWorkgroupSize;
    return HZBMipDispatchPlan{
        .constants = HZBReducePushConstants{
            .invOutResolution = math::vec2(
                1.0f / static_cast<float>(w),
                1.0f / static_cast<float>(h)),
        },
        .width = w,
        .height = h,
        .groupsX = std::max(1u, gx),
        .groupsY = std::max(1u, gy),
    };
}

}  // namespace mgfx::pbr
