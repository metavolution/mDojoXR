#pragma once

// Bounded cold construction evidence for logical scene texture slots. Bytes
// come from the immutable payload; shape/format are checked against the accepted
// Image after upload retirement. No native owner, handle or pixel readback here.
#include <array>
#include <cstdint>
#include <limits>
#include <vector>
#include <vulkan/vulkan_core.h>
#include "mgfx/scene/TextureMipLevels.h"

namespace mgfx::scene {

struct TextureContentRecord {
    std::array<char, 64> sha256{};
    std::uint64_t byteCount = 0;
    std::uint32_t width = 0, height = 0, mipLevels = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    std::int32_t role = -1; // TextureSource::Role, describing cooked input.
    bool sourceDecodeSucceeded = false; // This logical input, including cache hits.

    [[nodiscard]] bool valid() const noexcept {
        if (width == 0 || height == 0 || role < 0 || role > 4) return false;
        for (const char c : sha256) {
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
        }
        std::uint32_t blockEdge = 1, blockBytes = 4;
        switch (format) {
            case VK_FORMAT_R8G8B8A8_UNORM:
            case VK_FORMAT_R8G8B8A8_SRGB: break;
            case VK_FORMAT_BC5_UNORM_BLOCK:
            case VK_FORMAT_BC7_UNORM_BLOCK:
            case VK_FORMAT_BC7_SRGB_BLOCK:
            case VK_FORMAT_EAC_R11G11_UNORM_BLOCK:
            case VK_FORMAT_ASTC_4x4_UNORM_BLOCK:
            case VK_FORMAT_ASTC_4x4_SRGB_BLOCK: blockEdge = 4; blockBytes = 16; break;
            case VK_FORMAT_ASTC_6x6_UNORM_BLOCK:
            case VK_FORMAT_ASTC_6x6_SRGB_BLOCK: blockEdge = 6; blockBytes = 16; break;
            default: return false; // This schema covers the ten payload formats.
        }
        // Accept exactly a base-only footprint or the complete packed chain,
        // without overflowing even for forged UINT32_MAX extents.
        const auto fullLevels = fullTextureMipLevels(width, height);
        if (mipLevels != 1 && mipLevels != fullLevels) return false;
        std::uint64_t total = 0;
        std::uint32_t w = width, h = height;
        constexpr auto limit = std::numeric_limits<std::uint64_t>::max();
        for (std::uint32_t level = 0; level < mipLevels; ++level) {
            const auto columns = (static_cast<std::uint64_t>(w) + blockEdge - 1) / blockEdge;
            const auto rows = (static_cast<std::uint64_t>(h) + blockEdge - 1) / blockEdge;
            if (columns > limit / blockBytes) return false;
            const auto rowBytes = columns * blockBytes;
            if (rows > (limit - total) / rowBytes) return false;
            total += rows * rowBytes;
            w = w > 1 ? w / 2 : 1;
            h = h > 1 ? h / 2 : 1;
        }
        return byteCount == total;
    }
};

struct TextureContentFacts {
    static constexpr std::uint32_t kMaxTextures = 512;
    bool known = false;
    std::uint64_t textureSlots = 0;
    std::vector<TextureContentRecord> textures; // Original logical order, including aliases.

    [[nodiscard]] bool valid() const noexcept {
        if (!known || textureSlots > kMaxTextures || textures.size() != textureSlots) return false;
        for (const auto& texture : textures) {
            if (!texture.valid()) return false;
        }
        return true; // Known empty is distinct from unavailable evidence.
    }
};

} // namespace mgfx::scene
