#pragma once
//
// mgfx/pbr/ScreenSpaceRaymarchPacker.h — Pure, NaN-safe Screen-Space Raymarch
// Resolution-Divisor, Target-Extent, and Workgroup Packer for SSCSPass & SSSRPass.
//
// Architectural Contract:
//   - Zero Vulkan device/handle dependencies; directly unit-testable on the CPU.
//   - Centralizes resolution-divisor clamping ([1, 4]), ceiling-divided target
//     extents (`(sceneDim + div - 1) / div`), 8x8 compute workgroup counts, and
//     `SSSRPushConstants` (16 bytes) for `sscs.comp` and `sssr.comp`.

#include <algorithm>
#include <cstdint>

namespace mgfx::pbr {

inline constexpr std::uint32_t kScreenSpaceRaymarchWorkgroupSize = 8u;
inline constexpr std::uint32_t kMinRaymarchResolutionDivisor = 1u;
inline constexpr std::uint32_t kMaxRaymarchResolutionDivisor = 4u;

struct RaymarchExtent2D {
    std::uint32_t width = 1u;
    std::uint32_t height = 1u;
};

struct RaymarchDispatchGroups {
    std::uint32_t groupsX = 1u;
    std::uint32_t groupsY = 1u;
};

struct SSSRPushConstants {
    std::uint32_t dispatchWidth = 1u;
    std::uint32_t dispatchHeight = 1u;
    std::uint32_t resolutionDivisor = 1u;
    std::uint32_t _pad0 = 0u;
};
static_assert(sizeof(SSSRPushConstants) == 16,
              "SSSRPushConstants must match sssr.comp push-constant layout (16 bytes)");

[[nodiscard]] inline constexpr std::uint32_t sanitizeRaymarchResolutionDivisor(
    std::uint32_t resolutionDivisor) noexcept {
    if (resolutionDivisor == 0u) return kMinRaymarchResolutionDivisor;
    return std::clamp(resolutionDivisor,
                      kMinRaymarchResolutionDivisor,
                      kMaxRaymarchResolutionDivisor);
}

[[nodiscard]] inline constexpr RaymarchExtent2D computeRaymarchTargetExtent(
    std::uint32_t sceneWidth,
    std::uint32_t sceneHeight,
    std::uint32_t resolutionDivisor = 1u) noexcept {
    const std::uint32_t div = sanitizeRaymarchResolutionDivisor(resolutionDivisor);
    return RaymarchExtent2D{
        .width = sceneWidth > 0u ? ((sceneWidth + div - 1u) / div) : 1u,
        .height = sceneHeight > 0u ? ((sceneHeight + div - 1u) / div) : 1u,
    };
}

[[nodiscard]] inline constexpr RaymarchDispatchGroups computeRaymarchDispatchGroups(
    std::uint32_t targetWidth,
    std::uint32_t targetHeight) noexcept {
    const std::uint32_t safeW = std::max(1u, targetWidth);
    const std::uint32_t safeH = std::max(1u, targetHeight);
    return RaymarchDispatchGroups{
        .groupsX = (safeW + kScreenSpaceRaymarchWorkgroupSize - 1u) /
                   kScreenSpaceRaymarchWorkgroupSize,
        .groupsY = (safeH + kScreenSpaceRaymarchWorkgroupSize - 1u) /
                   kScreenSpaceRaymarchWorkgroupSize,
    };
}

[[nodiscard]] inline constexpr SSSRPushConstants packSSSRPushConstants(
    std::uint32_t dispatchWidth,
    std::uint32_t dispatchHeight,
    std::uint32_t resolutionDivisor) noexcept {
    return SSSRPushConstants{
        .dispatchWidth = std::max(1u, dispatchWidth),
        .dispatchHeight = std::max(1u, dispatchHeight),
        .resolutionDivisor = sanitizeRaymarchResolutionDivisor(resolutionDivisor),
        ._pad0 = 0u,
    };
}

}  // namespace mgfx::pbr
