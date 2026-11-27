#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mgfx::pbr {

struct MotionBlurPushConstants {
    float strength = 0.0f;
};
static_assert(sizeof(MotionBlurPushConstants) == 4,
              "MotionBlurPushConstants must match motion_blur.comp push_constant layout");

struct MotionBlurDispatchGroups {
    std::uint32_t groupsX = 1u;
    std::uint32_t groupsY = 1u;
};

struct VRSTileExtent {
    std::uint32_t width = 1u;
    std::uint32_t height = 1u;
};

struct VRSDispatchGroups {
    std::uint32_t groupsX = 1u;
    std::uint32_t groupsY = 1u;
};

[[nodiscard]] inline MotionBlurPushConstants packMotionBlurPushConstants(
    float strength,
    bool enabled = true) noexcept {
    MotionBlurPushConstants pc{};
    if (!enabled || !std::isfinite(strength) || strength <= 0.0f) {
        pc.strength = 0.0f;
        return pc;
    }
    pc.strength = std::clamp(strength, 0.0f, 4.0f);
    return pc;
}

[[nodiscard]] inline constexpr MotionBlurDispatchGroups computeMotionBlurDispatchGroups(
    std::uint32_t width,
    std::uint32_t height) noexcept {
    const std::uint32_t safeW = std::max(1u, width);
    const std::uint32_t safeH = std::max(1u, height);
    return MotionBlurDispatchGroups{
        (safeW + 7u) / 8u,
        (safeH + 7u) / 8u,
    };
}

[[nodiscard]] inline constexpr VRSTileExtent computeVRSTileExtent(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight) noexcept {
    const std::uint32_t safeW = std::max(1u, sourceWidth);
    const std::uint32_t safeH = std::max(1u, sourceHeight);
    return VRSTileExtent{
        (safeW + 15u) / 16u,
        (safeH + 15u) / 16u,
    };
}

[[nodiscard]] inline constexpr VRSDispatchGroups computeVRSDispatchGroups(
    std::uint32_t tileWidth,
    std::uint32_t tileHeight) noexcept {
    const std::uint32_t safeW = std::max(1u, tileWidth);
    const std::uint32_t safeH = std::max(1u, tileHeight);
    return VRSDispatchGroups{
        (safeW + 7u) / 8u,
        (safeH + 7u) / 8u,
    };
}

} // namespace mgfx::pbr
