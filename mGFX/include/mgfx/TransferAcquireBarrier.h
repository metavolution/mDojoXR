#pragma once

#include "mgfx/FrameRenderTypes.h"
#include "mgfx/vk/Buffer.h"

namespace mgfx {

// The paired transfer release uses this same exact byte range. Call only for
// distinct queue families; same-family visibility is handled by the uploader.
inline VkBufferMemoryBarrier2 bufferAcquireBarrier(const BufferAcquire& acquire,
                                                   std::uint32_t transferFamily,
                                                   std::uint32_t graphicsFamily) noexcept {
    VkBufferMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
    barrier.srcAccessMask = VK_ACCESS_2_NONE;
    barrier.dstStageMask = acquire.dstStageMask;
    barrier.dstAccessMask = acquire.dstAccessMask;
    barrier.srcQueueFamilyIndex = transferFamily;
    barrier.dstQueueFamilyIndex = graphicsFamily;
    barrier.buffer = acquire.buffer->handle();
    barrier.offset = acquire.offset;
    barrier.size = acquire.size;
    return barrier;
}

} // namespace mgfx
