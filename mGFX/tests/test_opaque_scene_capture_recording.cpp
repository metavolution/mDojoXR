#include "../src/OpaqueSceneCaptureRecording.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
enum class Kind { Copy, Blit, Barrier };
struct Event {
    Kind kind;
    VkImage src{};
    VkImage dst{};
    VkImageCopy copy{};
    VkImageBlit blit{};
    VkImageMemoryBarrier2 barrier{};
    VkFilter filter{};
    bool layoutsValid = false;
};
std::vector<Event> events;
VkImage image(std::uintptr_t value) { return reinterpret_cast<VkImage>(value); }
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
}

extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdCopyImage(VkCommandBuffer,
    VkImage src, VkImageLayout srcLayout, VkImage dst, VkImageLayout dstLayout,
    std::uint32_t count, const VkImageCopy* regions) {
    Event event{Kind::Copy}; event.src = src; event.dst = dst;
    event.layoutsValid = count == 1 && srcLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL &&
        dstLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    if (count == 1) event.copy = regions[0];
    events.push_back(event);
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdBlitImage(VkCommandBuffer,
    VkImage src, VkImageLayout srcLayout, VkImage dst, VkImageLayout dstLayout,
    std::uint32_t count, const VkImageBlit* regions, VkFilter filter) {
    Event event{Kind::Blit}; event.src = src; event.dst = dst; event.filter = filter;
    event.layoutsValid = count == 1 && srcLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL &&
        dstLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    if (count == 1) event.blit = regions[0];
    events.push_back(event);
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer,
    const VkDependencyInfo* info) {
    Event event{Kind::Barrier};
    event.layoutsValid = info->imageMemoryBarrierCount == 1 &&
        info->memoryBarrierCount == 0 && info->bufferMemoryBarrierCount == 0;
    if (event.layoutsValid) event.barrier = info->pImageMemoryBarriers[0];
    events.push_back(event);
}

namespace {
void check(mgfx::OpaqueSceneCaptureMode mode, VkExtent2D source, VkExtent2D target,
           std::uint32_t mips) {
    const mgfx::OpaqueSceneCaptureRecording request{image(1), image(2), source, target, mips, mode};
    require(request.valid(), "expected capture request to be valid");
    events.clear();
    mgfx::recordOpaqueSceneCapture(VK_NULL_HANDLE, request);
    require(events.size() == 1 + (mips - 1) * 3, "wrong command count");
    const auto& first = events.front();
    require(first.layoutsValid && first.src == request.source && first.dst == request.destination,
            "wrong source/destination or transfer layouts");
    if (mode == mgfx::OpaqueSceneCaptureMode::FullResolutionReference) {
        require(first.kind == Kind::Copy && first.copy.extent.width == source.width &&
                first.copy.extent.height == source.height && first.copy.extent.depth == 1 &&
                first.copy.srcSubresource.mipLevel == 0 && first.copy.dstSubresource.mipLevel == 0,
                "reference copy must cover mip zero at full resolution");
    } else {
        require(first.kind == Kind::Blit && first.filter == VK_FILTER_LINEAR &&
                first.blit.srcOffsets[1].x == static_cast<std::int32_t>(source.width) &&
                first.blit.srcOffsets[1].y == static_cast<std::int32_t>(source.height) &&
                first.blit.dstOffsets[1].x == static_cast<std::int32_t>(target.width) &&
                first.blit.dstOffsets[1].y == static_cast<std::int32_t>(target.height),
                "half-size mip zero must use the exact linear blit footprint");
    }
    for (std::uint32_t mip = 1; mip < mips; ++mip) {
        const auto& intoSource = events[1 + (mip - 1) * 3];
        const auto& blit = events[2 + (mip - 1) * 3];
        const auto& restore = events[3 + (mip - 1) * 3];
        const VkExtent2D next{std::max(target.width / 2, 1u), std::max(target.height / 2, 1u)};
        require(intoSource.kind == Kind::Barrier && intoSource.layoutsValid &&
                intoSource.barrier.image == request.destination &&
                intoSource.barrier.subresourceRange.baseMipLevel == mip - 1 &&
                intoSource.barrier.subresourceRange.levelCount == 1 &&
                intoSource.barrier.oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL &&
                intoSource.barrier.newLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL &&
                (intoSource.barrier.srcAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT) &&
                (intoSource.barrier.dstAccessMask & VK_ACCESS_2_TRANSFER_READ_BIT),
                "mip producer-to-blit barrier is incorrect");
        require(blit.kind == Kind::Blit && blit.layoutsValid && blit.src == request.destination &&
                blit.dst == request.destination && blit.filter == VK_FILTER_LINEAR &&
                blit.blit.srcSubresource.mipLevel == mip - 1 && blit.blit.dstSubresource.mipLevel == mip &&
                blit.blit.srcOffsets[1].x == static_cast<std::int32_t>(target.width) &&
                blit.blit.srcOffsets[1].y == static_cast<std::int32_t>(target.height) &&
                blit.blit.dstOffsets[1].x == static_cast<std::int32_t>(next.width) &&
                blit.blit.dstOffsets[1].y == static_cast<std::int32_t>(next.height),
                "mip blit dimensions or indices are incorrect");
        require(restore.kind == Kind::Barrier && restore.layoutsValid &&
                restore.barrier.image == request.destination &&
                restore.barrier.subresourceRange.baseMipLevel == mip - 1 &&
                restore.barrier.subresourceRange.levelCount == 1 &&
                restore.barrier.oldLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL &&
                restore.barrier.newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL &&
                (restore.barrier.srcAccessMask & VK_ACCESS_2_TRANSFER_READ_BIT) &&
                (restore.barrier.dstAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT),
                "source mip must return to the graph's transfer-destination layout");
        target = next;
    }
}
}

int main() {
    try {
        using Mode = mgfx::OpaqueSceneCaptureMode;
        check(Mode::FullResolutionReference, {7, 5}, {7, 5}, 3);
        check(Mode::HalfResolutionPyramid, {7, 5}, {3, 2}, 2);
        check(Mode::HalfResolutionPyramid, {1, 1}, {1, 1}, 1);
        check(Mode::FullResolutionReference, {2, 1}, {2, 1}, 2);
        mgfx::OpaqueSceneCaptureRecording bad{image(1), image(2), {7, 5}, {7, 5}, 3,
                                               Mode::HalfResolutionPyramid};
        require(!bad.valid(), "wrong capture extent must be rejected");
        bad.captureExtent = {3, 2}; bad.mipLevels = 3;
        require(!bad.valid(), "wrong mip count must be rejected");
        bad.mipLevels = 2; bad.destination = bad.source;
        require(!bad.valid(), "capture source and destination must differ");
        std::cout << "PASS capture copy/blit, mip barriers, odd/tiny extents and rejection\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
}
