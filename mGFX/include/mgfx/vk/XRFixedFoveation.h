#pragma once

#include <cstdint>
#include <vulkan/vulkan.h>

namespace mgfx::vk {

enum class XRFixedFoveationLevel : std::uint8_t { None, Low, Medium, High };

[[nodiscard]] constexpr const char* xrFixedFoveationLevelName(XRFixedFoveationLevel level) noexcept {
    switch (level) {
    case XRFixedFoveationLevel::None: return "none";
    case XRFixedFoveationLevel::Low: return "low";
    case XRFixedFoveationLevel::Medium: return "medium";
    case XRFixedFoveationLevel::High: return "high";
    }
    return "unknown";
}

// Optional startup intent, distinct from no density-profile request. OpenXR's
// returned map record has no format field: the host must explicitly supply the
// runtime format contract. Only the R8G8/deferred/subsampled candidate is owned
// here; successful physical queries do not establish the runtime image format.
struct XRFixedFoveationRequest {
    XRFixedFoveationLevel level = XRFixedFoveationLevel::None;
    VkFormat mapFormat = VK_FORMAT_UNDEFINED;
    bool dynamic = false;
};

[[nodiscard]] constexpr bool validXRFixedFoveationRequest(
    const XRFixedFoveationRequest& request) noexcept {
    return (request.level == XRFixedFoveationLevel::None ||
            request.level == XRFixedFoveationLevel::Low ||
            request.level == XRFixedFoveationLevel::Medium ||
            request.level == XRFixedFoveationLevel::High) &&
           request.mapFormat == VK_FORMAT_R8G8_UNORM;
}

// API-accepted profile intent, not a per-pixel density measurement or render
// admission. Vertical offset is zero.
struct XRFixedFoveationState {
    XRFixedFoveationRequest requested{};
    XRFixedFoveationLevel appliedLevel = XRFixedFoveationLevel::None;
    bool dynamic = false;
    VkImageCreateFlags requestedColorImageFlags = VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT;
    VkImageViewCreateFlags mapViewFlags = VK_IMAGE_VIEW_CREATE_FRAGMENT_DENSITY_MAP_DEFERRED_BIT_EXT;
};

// Borrowed handles valid only while this waited image and owner generation live.
// Views are application-owned; both images belong to the runtime. No frame-slot
// index is involved in this association, and no density contents are inferred.
struct XRAcquiredDensityMap {
    VkImage colorImage = VK_NULL_HANDLE;
    VkImage densityImage = VK_NULL_HANDLE;
    VkImageView densityView = VK_NULL_HANDLE;
    VkExtent2D extent{0, 0};
    std::uint32_t eyeIndex = 0;
    std::uint32_t imageIndex = 0;
    std::uint64_t generation = 0;
};

} // namespace mgfx::vk
