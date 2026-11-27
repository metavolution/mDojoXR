#pragma once

#include <mgfx/nature/ProceduralMaterial.h>
#include <vulkan/vulkan_core.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace mgfx::nature::detail {

// Prepare extent-only copy regions once for repeated bake recordings.
struct BakePlan {
    std::uint32_t extent = 0, mipCount = 0, chainPixels = 0;
    VkDeviceSize scratchBytes = 0;
    // The largest supported chain is 1024 -> 1. Guard this bound below if
    // extent admission is expanded, before writing any copy regions.
    std::array<std::array<VkBufferImageCopy, 11>, 3> copies{};
};

inline BakePlan makeBakePlan(std::uint32_t extent, std::uint64_t maxPayloadBytes,
                             std::size_t outputCount = 1) {
    const auto footprint = materialBakeFootprint(extent);
    if (footprint.totalBytes == 0)
        throw std::invalid_argument("material extent must be 512 or 1024");
    // Divide before multiplying so even an untrusted count cannot overflow.
    if (maxPayloadBytes < footprint.scratchBytes ||
        outputCount > (maxPayloadBytes - footprint.scratchBytes) / footprint.outputBytes)
        throw std::runtime_error("nature material exceeds payload budget");

    BakePlan plan;
    plan.extent = extent;
    plan.scratchBytes = footprint.scratchBytes;
    for (std::uint32_t n = extent; n; n /= 2) {
        if (plan.mipCount == plan.copies[0].size())
            throw std::runtime_error("nature material exceeds mip layout capacity");
        ++plan.mipCount;
    }
    for (std::uint32_t n = extent; n; n /= 2) plan.chainPixels += n * n;
    for (std::uint32_t channel = 0; channel < plan.copies.size(); ++channel) {
        std::uint32_t offset = 0, size = extent;
        for (std::uint32_t mip = 0; mip < plan.mipCount; ++mip) {
            auto& copy = plan.copies[channel][mip];
            copy.bufferOffset = (std::uint64_t(channel) * plan.chainPixels + offset) * 4;
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1};
            copy.imageExtent = {size, size, 1};
            offset += size * size;
            size /= 2;
        }
    }
    return plan;
}

} // namespace mgfx::nature::detail
