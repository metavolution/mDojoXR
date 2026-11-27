// mgfx/vk/PresentModePolicy.h -- explicit desktop pacing preference.
#pragma once

#include <span>
#include <string_view>

#include <vulkan/vulkan.h>

namespace mgfx::vk {

// An explicit uncapped request outranks the interactive MAILBOX preference.
// If IMMEDIATE is unavailable, MAILBOX remains a useful low-latency fallback;
// FIFO is the Vulkan-required final fallback.
[[nodiscard]] inline VkPresentModeKHR selectPresentMode(
    std::span<const VkPresentModeKHR> available,
    bool preferMailbox,
    bool preferImmediate) noexcept {
    const auto contains = [available](VkPresentModeKHR candidate) {
        for (const auto mode : available) {
            if (mode == candidate) return true;
        }
        return false;
    };
    if (preferImmediate && contains(VK_PRESENT_MODE_IMMEDIATE_KHR)) {
        return VK_PRESENT_MODE_IMMEDIATE_KHR;
    }
    if (preferMailbox && contains(VK_PRESENT_MODE_MAILBOX_KHR)) {
        return VK_PRESENT_MODE_MAILBOX_KHR;
    }
    return VK_PRESENT_MODE_FIFO_KHR;
}

[[nodiscard]] inline constexpr std::string_view presentModeName(
    VkPresentModeKHR mode) noexcept {
    switch (mode) {
        case VK_PRESENT_MODE_IMMEDIATE_KHR: return "immediate";
        case VK_PRESENT_MODE_MAILBOX_KHR: return "mailbox";
        case VK_PRESENT_MODE_FIFO_KHR: return "fifo";
        case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "fifo-relaxed";
        default: return "other";
    }
}

}  // namespace mgfx::vk
