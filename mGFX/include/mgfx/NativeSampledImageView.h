#pragma once

#include <string_view>
#include <vulkan/vulkan.h>

namespace mgfx {

// Borrowed, renderer-native identity for one sampled image. Lifetime is owned
// by the payload/resource bundle that carries this value; the view itself does
// not retain or synchronize anything. Keeping descriptor and RenderGraph facts
// in one value prevents the shader from sampling a different physical image
// than the graph declares.
struct NativeSampledImageView {
    std::string_view graphResourceName{};
    VkImage image = VK_NULL_HANDLE;
    VkImageView imageView = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent3D extent{};
    VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageLayout sampledLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkPipelineStageFlags2 sampledStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    VkAccessFlags2 sampledAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;

    [[nodiscard]] bool valid() const noexcept {
        return !graphResourceName.empty()
            && image != VK_NULL_HANDLE
            && imageView != VK_NULL_HANDLE
            && sampler != VK_NULL_HANDLE
            && format != VK_FORMAT_UNDEFINED
            && extent.width != 0U && extent.height != 0U && extent.depth != 0U
            && aspectMask != 0U
            && sampledLayout != VK_IMAGE_LAYOUT_UNDEFINED
            && sampledStageMask != VK_PIPELINE_STAGE_2_NONE
            && sampledAccessMask != VK_ACCESS_2_NONE;
    }

    [[nodiscard]] VkDescriptorImageInfo descriptorInfo() const noexcept {
        return {
            .sampler = sampler,
            .imageView = imageView,
            .imageLayout = sampledLayout,
        };
    }
};

} // namespace mgfx
