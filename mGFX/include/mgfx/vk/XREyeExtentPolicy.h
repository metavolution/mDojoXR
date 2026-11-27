#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <vulkan/vulkan.h>

namespace mgfx::vk {

// Fixed allocation-time pixel policy. Scale is linear per axis, not pixel area.
// Never change FOV/poses or resize runtime images inside a begun XR frame.
inline void requireXREyeRenderScale(float scale) {
    if (!std::isfinite(scale) || scale < 0.5f || scale > 1.0f)
        throw std::invalid_argument("XR eye render scale must be finite in [0.5, 1.0]");
}

inline void requireXREyeExtentRequest(
    float scale, std::optional<VkExtent2D> fixedExtent) {
    requireXREyeRenderScale(scale);
    if (fixedExtent && (fixedExtent->width == 0 || fixedExtent->height == 0 || scale != 1.0f))
        throw std::invalid_argument("Fixed XR eye extent requires nonzero dimensions and scale 1.0");
}

[[nodiscard]] inline VkExtent2D resolveXREyeExtent(
    VkExtent2D recommended, VkExtent2D maximum, float scale,
    std::optional<VkExtent2D> fixedExtent = std::nullopt) {
    requireXREyeExtentRequest(scale, fixedExtent);
    if (recommended.width == 0 || recommended.height == 0 ||
        recommended.width > maximum.width || recommended.height > maximum.height)
        throw std::invalid_argument("XR runtime recommended eye extent is invalid");
    if (fixedExtent) {
        if (fixedExtent->width > maximum.width || fixedExtent->height > maximum.height)
            throw std::invalid_argument("Fixed XR eye extent exceeds runtime limits");
        return *fixedExtent; // Exact allocation intent; never silently clamp or scale.
    }
    // Float scale is promoted before arithmetic; floor never exceeds the
    // admitted recommendation. A tiny valid runtime dimension stays nonzero.
    return {
        std::max(1u, static_cast<uint32_t>(std::floor(double(recommended.width) * scale))),
        std::max(1u, static_cast<uint32_t>(std::floor(double(recommended.height) * scale))),
    };
}

} // namespace mgfx::vk
