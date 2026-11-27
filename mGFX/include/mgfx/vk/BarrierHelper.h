// mgfx/vk/BarrierHelper.h — Helper functions for Vulkan synchronization
#pragma once

#include <vulkan/vulkan.h>

namespace mgfx::vk {

// EDUCATIONAL: Memory barriers ensure that memory writes from one set of pipeline stages
// are made visible to memory reads in another set of pipeline stages. Vulkan 1.3 introduced
// Synchronization2, which simplifies the barrier API significantly compared to Vulkan 1.0.

/**
 * Creates a fully zero-initialized VkMemoryBarrier2 struct to prevent compiler warnings,
 * setting up a global memory barrier between specified pipeline stages and access types.
 */
inline VkMemoryBarrier2 makeMemoryBarrier2(
    VkPipelineStageFlags2 srcStageMask,
    VkAccessFlags2 srcAccessMask,
    VkPipelineStageFlags2 dstStageMask,
    VkAccessFlags2 dstAccessMask) noexcept
{
    VkMemoryBarrier2 b{};
    b.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    b.pNext = nullptr;
    b.srcStageMask = srcStageMask;
    b.srcAccessMask = srcAccessMask;
    b.dstStageMask = dstStageMask;
    b.dstAccessMask = dstAccessMask;
    return b;
}

/**
 * Executes a pipeline barrier command using a single global memory barrier.
 * This is widely used between compute passes and graphics passes to ensure buffers
 * written by compute shaders are fully visible before being drawn/read.
 */
inline void cmdPipelineBarrier(VkCommandBuffer cmd, const VkMemoryBarrier2& b) noexcept {
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.pNext = nullptr;
    dep.dependencyFlags = 0;
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &b;
    dep.bufferMemoryBarrierCount = 0;
    dep.pBufferMemoryBarriers = nullptr;
    dep.imageMemoryBarrierCount = 0;
    dep.pImageMemoryBarriers = nullptr;
    
    vkCmdPipelineBarrier2(cmd, &dep);
}

/**
 * Creates and executes a global memory barrier command in one shot.
 */
inline void cmdGlobalMemoryBarrier(
    VkCommandBuffer cmd,
    VkPipelineStageFlags2 srcStageMask,
    VkAccessFlags2 srcAccessMask,
    VkPipelineStageFlags2 dstStageMask,
    VkAccessFlags2 dstAccessMask) noexcept
{
    VkMemoryBarrier2 b = makeMemoryBarrier2(srcStageMask, srcAccessMask, dstStageMask, dstAccessMask);
    cmdPipelineBarrier(cmd, b);
}

/**
 * Helper to easily construct a dependency info struct for image memory barriers.
 */
inline void cmdImageMemoryBarrier(VkCommandBuffer cmd, const VkImageMemoryBarrier2& imgBarrier) noexcept {
    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.pNext = nullptr;
    dep.dependencyFlags = 0;
    dep.memoryBarrierCount = 0;
    dep.pMemoryBarriers = nullptr;
    dep.bufferMemoryBarrierCount = 0;
    dep.pBufferMemoryBarriers = nullptr;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &imgBarrier;

    vkCmdPipelineBarrier2(cmd, &dep);
}

} // namespace mgfx::vk
