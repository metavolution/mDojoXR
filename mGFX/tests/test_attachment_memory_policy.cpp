#include "mgfx/SceneTargetLifecycle.h"
#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>

struct Device {
    VkPhysicalDeviceMemoryProperties props{};
    const VkPhysicalDeviceMemoryProperties& memoryProps() const { return props; }
};
struct Context {
    Device dev;
    std::array<std::uint32_t, 3> calls{};
    int count = 0;
    VkResult firstResult = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    Device& device() { return dev; }
    VkResult allocateMemory(const VkMemoryAllocateInfo* info, const VkAllocationCallbacks*, VkDeviceMemory*) {
        calls.at(count++) = info->memoryTypeIndex;
        return info->memoryTypeIndex == 0 ? firstResult : VK_SUCCESS;
    }
};
int main() {
    Context ctx;
    ctx.dev.props.memoryTypeCount = 2;
    ctx.dev.props.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT;
    ctx.dev.props.memoryTypes[1].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    VkMemoryRequirements req{};
    req.size = 4096; req.memoryTypeBits = 3;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    auto result = mgfx::vk::allocateAttachmentMemoryWithLazyFallback(ctx, req, VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT, &memory);
    if (result != VK_SUCCESS || ctx.count != 2 || ctx.calls[0] != 0 || ctx.calls[1] != 1) {
        std::cerr << "fallback failed: result=" << result << " calls=" << ctx.count << " first=" << ctx.calls[0] << " second=" << ctx.calls[1] << '\n';
        return 1;
    }
    ctx.count = 0;
    result = mgfx::vk::allocateAttachmentMemoryWithLazyFallback(ctx, req, 0, &memory);
    assert(result == VK_SUCCESS && ctx.count == 1 && ctx.calls[0] == 1);
    ctx.count = 0; req.memoryTypeBits = 1;
    result = mgfx::vk::allocateAttachmentMemoryWithLazyFallback(ctx, req, VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT, &memory);
    assert(result == VK_ERROR_OUT_OF_DEVICE_MEMORY && ctx.count == 1);
    ctx.count = 0; req.memoryTypeBits = 3; ctx.firstResult = VK_ERROR_DEVICE_LOST;
    result = mgfx::vk::allocateAttachmentMemoryWithLazyFallback(ctx, req, VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT, &memory);
    assert(result == VK_ERROR_DEVICE_LOST && ctx.count == 1);
    bool rejected = false;
    try { (void)mgfx::vk::findAttachmentMemoryTypeIndex(ctx.dev.props, 1, false); }
    catch (const std::runtime_error&) { rejected = true; }
    assert(rejected);
    std::cout << "target memory fallback checks passed\n";
}
