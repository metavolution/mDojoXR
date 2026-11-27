#pragma once

#include <vulkan/vulkan_core.h>

namespace mgfx::vk {

enum class FramePresentAction { Presented, Recreate, Fail };

// Called after a successful (possibly suboptimal) acquire and queue submit.
// A resize hint must never turn device/surface loss into ordinary recovery.
[[nodiscard]] constexpr FramePresentAction resolveFramePresentAction(
    VkResult acquireResult, VkResult presentResult, bool resized) noexcept {
    if (presentResult != VK_SUCCESS &&
        presentResult != VK_SUBOPTIMAL_KHR &&
        presentResult != VK_ERROR_OUT_OF_DATE_KHR) {
        return FramePresentAction::Fail;
    }
    if (resized || acquireResult == VK_SUBOPTIMAL_KHR ||
        presentResult == VK_SUBOPTIMAL_KHR ||
        presentResult == VK_ERROR_OUT_OF_DATE_KHR) {
        return FramePresentAction::Recreate;
    }
    return FramePresentAction::Presented;
}

} // namespace mgfx::vk
