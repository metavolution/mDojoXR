#pragma once

#include <vulkan/vulkan_core.h>

namespace mgfx::vk {

// Keep the native result intact. The function argument permits a device-free
// failure test of the same wrapper used by Device, without a global test hook.
[[nodiscard]] inline VkResult checkedDeviceWaitIdle(
    VkDevice device, PFN_vkDeviceWaitIdle wait) noexcept {
    if (device == VK_NULL_HANDLE || wait == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    return wait(device);
}

} // namespace mgfx::vk
