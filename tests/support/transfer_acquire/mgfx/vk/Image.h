#pragma once
#include <vulkan/vulkan.h>
namespace mgfx::vk {
// Isolated native-owner double; this contract links no mGFX/Vulkan owners.
class Image {
public:
    explicit Image(VkImage handle) : m_handle(handle) {}
    VkImage handle() const noexcept { return m_handle; }
private:
    VkImage m_handle;
};
}
