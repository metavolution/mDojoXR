#pragma once

#include "mgfx/OpaqueSceneCapturePolicy.h"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdint>
#include <limits>

namespace mgfx {

// The graph enters and exits this recording with the whole destination in
// TRANSFER_DST. Only the mip currently used as a blit source leaves it.
struct OpaqueSceneCaptureRecording {
    VkImage source = VK_NULL_HANDLE;
    VkImage destination = VK_NULL_HANDLE;
    VkExtent2D sourceExtent{};
    VkExtent2D captureExtent{};
    std::uint32_t mipLevels = 0;
    OpaqueSceneCaptureMode mode = OpaqueSceneCaptureMode::HalfResolutionPyramid;

    [[nodiscard]] bool valid() const noexcept {
        const auto expected = resolveOpaqueSceneCaptureLayout(mode, sourceExtent.width, sourceExtent.height);
        constexpr auto maxOffset = static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max());
        return source != VK_NULL_HANDLE && destination != VK_NULL_HANDLE && source != destination &&
            expected.valid() && sourceExtent.width <= maxOffset && sourceExtent.height <= maxOffset &&
            captureExtent.width == expected.width && captureExtent.height == expected.height &&
            mipLevels == expected.mipLevels;
    }
};

inline void opaqueCaptureMipBarrier(VkCommandBuffer cmd, VkImage image, std::uint32_t mip,
        VkImageLayout oldLayout, VkImageLayout newLayout,
        VkAccessFlags2 sourceAccess, VkAccessFlags2 destinationAccess) noexcept {
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    barrier.srcAccessMask = sourceAccess;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    barrier.dstAccessMask = destinationAccess;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 1, 0, 1};
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dependency);
}

// Call only after valid() and graph admission. The source is single-sampled
// completed opaque HDR and is already in TRANSFER_SRC_OPTIMAL.
inline void recordOpaqueSceneCapture(VkCommandBuffer cmd,
        const OpaqueSceneCaptureRecording& capture) noexcept {
    const auto extent3 = [](VkExtent2D extent) {
        return VkOffset3D{static_cast<std::int32_t>(extent.width),
                          static_cast<std::int32_t>(extent.height), 1};
    };
    if (capture.mode == OpaqueSceneCaptureMode::FullResolutionReference) {
        VkImageCopy copy{};
        copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.extent = {capture.sourceExtent.width, capture.sourceExtent.height, 1};
        vkCmdCopyImage(cmd, capture.source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       capture.destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    } else {
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[1] = extent3(capture.sourceExtent);
        blit.dstOffsets[1] = extent3(capture.captureExtent);
        vkCmdBlitImage(cmd, capture.source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       capture.destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &blit, VK_FILTER_LINEAR);
    }

    VkExtent2D sourceExtent = capture.captureExtent;
    for (std::uint32_t mip = 1; mip < capture.mipLevels; ++mip) {
        const VkExtent2D destinationExtent{std::max(sourceExtent.width / 2, 1u),
                                           std::max(sourceExtent.height / 2, 1u)};
        opaqueCaptureMipBarrier(cmd, capture.destination, mip - 1,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip - 1, 0, 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1};
        blit.srcOffsets[1] = extent3(sourceExtent);
        blit.dstOffsets[1] = extent3(destinationExtent);
        vkCmdBlitImage(cmd, capture.destination, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       capture.destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &blit, VK_FILTER_LINEAR);
        opaqueCaptureMipBarrier(cmd, capture.destination, mip - 1,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_ACCESS_2_TRANSFER_READ_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        sourceExtent = destinationExtent;
    }
}

} // namespace mgfx
