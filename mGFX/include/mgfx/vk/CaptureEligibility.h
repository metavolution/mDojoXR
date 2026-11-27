#pragma once

#include <vulkan/vulkan_core.h>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace mgfx::vk {

enum class CaptureReadbackIssue {
    None, ZeroExtent, UnsupportedXr, MissingTransferSource, UnsupportedFormat, SizeOverflow,
    AllocationFailed
};

inline const char* captureReadbackIssueName(CaptureReadbackIssue issue) noexcept {
    switch (issue) {
    case CaptureReadbackIssue::None: return "none";
    case CaptureReadbackIssue::ZeroExtent: return "zero extent (deferred)";
    case CaptureReadbackIssue::UnsupportedXr: return "XR capture unsupported";
    case CaptureReadbackIssue::MissingTransferSource: return "swapchain lacks transfer-source usage";
    case CaptureReadbackIssue::UnsupportedFormat: return "capture requires RGBA8 or BGRA8";
    case CaptureReadbackIssue::SizeOverflow: return "capture byte count overflow";
    case CaptureReadbackIssue::AllocationFailed: return "capture readback allocation failed";
    }
    return "unknown capture issue";
}

// Only explicit native allocation exhaustion is local to an optional capture;
// device/surface loss and unclassified failures keep their ordinary ownership.
[[nodiscard]] constexpr bool captureAllocationFailureRecoverable(VkResult result) noexcept {
    return result == VK_ERROR_OUT_OF_HOST_MEMORY || result == VK_ERROR_OUT_OF_DEVICE_MEMORY;
}

struct CaptureEligibility {
    CaptureReadbackIssue issue = CaptureReadbackIssue::None;
    VkDeviceSize bytes = 0;
};

// Check the usage of the actual allocation, not just physical-device support.
// The existing encoder contract accepts only tightly packed four-byte pixels.
inline CaptureEligibility captureEligibility(VkExtent2D extent, VkFormat format,
    VkImageUsageFlags usage, bool xr) noexcept {
    if (!extent.width || !extent.height) return {CaptureReadbackIssue::ZeroExtent, 0};
    if (xr) return {CaptureReadbackIssue::UnsupportedXr, 0};
    if (!(usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
        return {CaptureReadbackIssue::MissingTransferSource, 0};
    switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_SRGB: break;
    default: return {CaptureReadbackIssue::UnsupportedFormat, 0};
    }
    const std::uint64_t pixels = std::uint64_t(extent.width) * extent.height;
    if (pixels > std::numeric_limits<VkDeviceSize>::max() / 4
        || pixels > std::numeric_limits<std::size_t>::max() / 4)
        return {CaptureReadbackIssue::SizeOverflow, 0};
    return {CaptureReadbackIssue::None, pixels * 4};
}

} // namespace mgfx::vk
