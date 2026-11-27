#pragma once

// Backend-private storage arithmetic for the tightly packed upload helpers.
// This is deliberately a bounded format set, not image/device capability
// admission. Scene payloads retain their separate, Vulkan-free format ABI.
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>

#include <vulkan/vulkan.h>

namespace mgfx::vk::detail {

struct ImageCopyBlock {
    std::uint32_t width;
    std::uint32_t height;
    std::size_t bytes;
};

[[nodiscard]] inline ImageCopyBlock imageCopyBlock(
    VkFormat format, VkImageAspectFlags aspect) {
    if (aspect == VK_IMAGE_ASPECT_COLOR_BIT) {
        switch (format) {
            case VK_FORMAT_R8_UNORM:
                return {1, 1, 1};
            case VK_FORMAT_R8G8_UNORM:
            case VK_FORMAT_R16_SFLOAT:
                return {1, 1, 2};
            case VK_FORMAT_R8G8B8A8_UNORM:
            case VK_FORMAT_R8G8B8A8_SRGB:
            case VK_FORMAT_B8G8R8A8_UNORM:
            case VK_FORMAT_B8G8R8A8_SRGB:
            case VK_FORMAT_R16G16_SFLOAT:
            case VK_FORMAT_R32_SFLOAT:
            case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
            case VK_FORMAT_E5B9G9R9_UFLOAT_PACK32:
                return {1, 1, 4};
            case VK_FORMAT_R16G16B16A16_SFLOAT:
            case VK_FORMAT_R32G32_SFLOAT:
                return {1, 1, 8};
            case VK_FORMAT_R32G32B32A32_SFLOAT:
                return {1, 1, 16};
            case VK_FORMAT_BC5_UNORM_BLOCK:
            case VK_FORMAT_BC7_UNORM_BLOCK:
            case VK_FORMAT_BC7_SRGB_BLOCK:
            case VK_FORMAT_ASTC_4x4_UNORM_BLOCK:
            case VK_FORMAT_ASTC_4x4_SRGB_BLOCK:
            case VK_FORMAT_EAC_R11G11_UNORM_BLOCK:
                return {4, 4, 16};
            case VK_FORMAT_ASTC_6x6_UNORM_BLOCK:
            case VK_FORMAT_ASTC_6x6_SRGB_BLOCK:
                return {6, 6, 16};
            default:
                break;
        }
    } else if (aspect == VK_IMAGE_ASPECT_DEPTH_BIT) {
        switch (format) {
            case VK_FORMAT_D16_UNORM:
                return {1, 1, 2};
            case VK_FORMAT_D32_SFLOAT:
                return {1, 1, 4};
            default:
                break;
        }
    } else if (aspect == VK_IMAGE_ASPECT_STENCIL_BIT && format == VK_FORMAT_S8_UINT) {
        return {1, 1, 1};
    }
    // Combined depth/stencil, planar and unlisted formats need an explicit
    // aspect/storage contract before these convenience helpers can admit them.
    throw std::invalid_argument("Unsupported tightly packed image copy format/aspect");
}

[[nodiscard]] inline std::size_t tightlyPackedImageCopyBytes(
    VkFormat format, VkImageAspectFlags aspect, VkExtent3D extent,
    std::uint32_t layerCount = 1) {
    if (extent.width == 0 || extent.height == 0 || extent.depth == 0 || layerCount == 0)
        throw std::invalid_argument("Image copy extent and layer count must be nonzero");
    const auto block = imageCopyBlock(format, aspect);
    // ceil(n / b) without overflowing n + b - 1 at UINT32_MAX.
    const auto blocksX = 1u + (extent.width - 1u) / block.width;
    const auto blocksY = 1u + (extent.height - 1u) / block.height;
    std::size_t bytes = block.bytes;
    const auto multiply = [&bytes](std::uint32_t count) {
        if (count > std::numeric_limits<std::size_t>::max() / bytes)
            throw std::overflow_error("Image copy byte count exceeds host size_t");
        bytes *= count;
    };
    multiply(blocksX);
    multiply(blocksY);
    multiply(extent.depth);
    multiply(layerCount);
    return bytes;
}

// All-zero bytes encode black for the admitted uncompressed color formats.
// A compressed all-zero block does not make that promise (notably BC7).
[[nodiscard]] inline std::size_t uncompressedColorTexelBytes(VkFormat format) {
    const auto block = imageCopyBlock(format, VK_IMAGE_ASPECT_COLOR_BIT);
    if (block.width != 1 || block.height != 1)
        throw std::invalid_argument("Black image fallback requires an uncompressed color format");
    return block.bytes;
}

} // namespace mgfx::vk::detail
