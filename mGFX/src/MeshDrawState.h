#pragma once

#include "mgfx/pbr/RenderSchema.h"
#include <vulkan/vulkan.h>
#include <cstdint>

namespace mgfx {

// Non-owning command-recording cache shared by mesh and shadow playback.
// Each playback owns its local instance; these handles never extend GPU lifetime.
struct MeshDrawState {
    std::uint32_t material = ~0u;
    VkBuffer instanceBuf = VK_NULL_HANDLE;
    VkDeviceSize instanceOffset = ~VkDeviceSize{0};
    VkBuffer vbo = VK_NULL_HANDLE;
    VkDeviceSize vboOffset = ~VkDeviceSize{0};
    VkBuffer ibo = VK_NULL_HANDLE;
    bool hasPushConstants = false;
    pbr::MeshPushConstantBlock lastPushConstants{};
};

} // namespace mgfx
