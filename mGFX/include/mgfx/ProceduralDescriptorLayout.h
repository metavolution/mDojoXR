#pragma once

#include <array>
#include <vulkan/vulkan.h>

namespace mgfx {

// The procedural/mist producer and pipeline must use identical definitions,
// including stages on bindings the selected fragment shader does not read.
inline constexpr VkShaderStageFlags kProceduralSharedStages =
    VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
inline constexpr std::array<VkDescriptorSetLayoutBinding, 4> kProceduralDescriptorBindings{{
    {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, kProceduralSharedStages, nullptr},
    {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, kProceduralSharedStages, nullptr},
    {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, kProceduralSharedStages, nullptr},
    {3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
}};

} // namespace mgfx
