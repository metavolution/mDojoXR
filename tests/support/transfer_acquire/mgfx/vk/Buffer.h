#pragma once
#include <vulkan/vulkan.h>
namespace mgfx::vk {
// Tests queue validation/lifetimes without allocating a native device.
class Buffer {
public:
    Buffer(VkBuffer handle, VkDeviceSize size) : m_handle(handle), m_size(size) {}
    VkBuffer handle() const noexcept { return m_handle; }
    VkDeviceSize size() const noexcept { return m_size; }
private:
    VkBuffer m_handle;
    VkDeviceSize m_size;
};
}
