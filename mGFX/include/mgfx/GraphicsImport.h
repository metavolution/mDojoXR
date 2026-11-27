#pragma once

#include <memory>
#include <cstdint>
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Image.h"

namespace mgfx {

// A completed transfer's destination, exact released range and first consumer.
// Enqueue only after AsyncUploader::flushAndWait succeeds. Each native resource
// is imported once; this is an ownership handoff, not an arbitrary upload API.
// Never send the same resource through the scene-adoption transfer-acquire path.
// The queue retains ownership through completion of its acquire submission;
// consumers must retain their own owners for subsequent reads. Sampled images
// enter graphics consumption in SHADER_READ_ONLY_OPTIMAL; any graph registration
// must use that initial layout, not discard the uploaded contents as UNDEFINED.
struct GraphicsImageImport {
    std::shared_ptr<vk::Image> owner;
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkPipelineStageFlags2 stages = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    VkAccessFlags2 access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
};

struct GraphicsBufferImport {
    std::shared_ptr<vk::Buffer> owner;
    VkDeviceSize offset = 0;
    VkDeviceSize size = 0;
    VkPipelineStageFlags2 stages = VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT;
    VkAccessFlags2 access = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
};

} // namespace mgfx
