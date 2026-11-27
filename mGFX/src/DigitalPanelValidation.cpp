#include "mgfx/DigitalPanel.h"

#include <algorithm>
#include <cmath>

namespace mgfx {
namespace {
bool powerOfTwo(std::uint32_t n) noexcept { return n && (n & (n - 1u)) == 0; }

bool validColor(const math::vec3& color) noexcept {
    return std::isfinite(color.x) && std::isfinite(color.y) && std::isfinite(color.z) &&
           color.x >= 0 && color.y >= 0 && color.z >= 0 &&
           color.x <= 16 && color.y <= 16 && color.z <= 16;
}
} // namespace

bool validDigitalPanelDescription(const DigitalPanelDescription& d) noexcept {
    if (d.contentId == 0 || d.columns == 0 || d.columns > 64 || d.rows == 0 || d.rows > 64 ||
        !powerOfTwo(d.atlasColumns) || d.atlasColumns > 8 ||
        !powerOfTwo(d.atlasRows) || d.atlasRows > 8 ||
        d.glyphCount == 0 || d.glyphCount > d.atlasColumns * d.atlasRows ||
        !powerOfTwo(d.cellPixels) || d.cellPixels < 16 || d.cellPixels > 64 ||
        !powerOfTwo(d.gutterPixels) || d.gutterPixels < 4 || d.gutterPixels > d.cellPixels / 4 ||
        !std::isfinite(d.safeMaxLod) || d.safeMaxLod < 0 ||
        std::floor(d.safeMaxLod) != d.safeMaxLod ||
        !validColor(d.foreground) || !validColor(d.background)) return false;

    // Gutter and cell are powers of two, so every admitted mip has aligned
    // whole-texel gutters. Avoid floating point logarithms at this boundary.
    std::uint32_t maxLod = 0;
    for (auto gutter = d.gutterPixels; gutter > 1; gutter >>= 1) ++maxLod;
    return d.safeMaxLod <= static_cast<float>(maxLod);
}

bool validDigitalPanelCells(const DigitalPanelDescription& d,
                            std::span<const DigitalPanelCell> cells) noexcept {
    if (!validDigitalPanelDescription(d) || cells.size() != std::size_t(d.columns) * d.rows)
        return false;
    for (const auto& cell : cells) {
        if (cell.glyphIndex >= d.glyphCount || !std::isfinite(cell.intensity) ||
            cell.intensity < 0 || cell.intensity > 1 || cell.reserved0 || cell.reserved1)
            return false;
    }
    return true;
}

bool validDigitalPanelAtlas(const DigitalPanelDescription& d,
                            const scene::TexturePayload& payload) noexcept {
    constexpr std::size_t maxBytes = 2u * 1024u * 1024u;
    // Check inexpensive bounds before any payload validation, traversal or allocation.
    if (!validDigitalPanelDescription(d) ||
        payload.format() != scene::TexturePayloadFormat::Rgba8Unorm ||
        payload.role() != scene::TextureSource::Role::LinearColor ||
        payload.width() != d.atlasColumns * d.cellPixels ||
        payload.height() != d.atlasRows * d.cellPixels ||
        payload.mipLevels() != scene::fullTextureMipLevels(payload.width(), payload.height()) ||
        payload.bytes().size() > maxBytes) return false;

    try {
        // The generic validator proves complete contiguous exact RGBA8 mip spans.
        if (!scene::validateTexturePayload(payload).ok) return false;
    } catch (...) {
        return false;
    }

    const auto bytes = payload.bytes();
    const auto mips = payload.mips();
    for (std::size_t p = 0; p < bytes.size(); p += 4) {
        if (bytes[p] != bytes[p + 1] || bytes[p] != bytes[p + 2] || bytes[p + 3] != 255)
            return false;
    }
    const auto& base = mips.front();
    for (std::uint32_t y = 0; y < base.height; ++y) {
        for (std::uint32_t x = 0; x < base.width; ++x) {
            const auto tile = (y / d.cellPixels) * d.atlasColumns + x / d.cellPixels;
            const auto localX = x % d.cellPixels;
            const auto localY = y % d.cellPixels;
            const bool gutter = localX < d.gutterPixels || localY < d.gutterPixels ||
                localX >= d.cellPixels - d.gutterPixels || localY >= d.cellPixels - d.gutterPixels;
            if ((gutter || tile >= d.glyphCount) &&
                bytes[base.offset + (std::size_t(y) * base.width + x) * 4] != 0)
                return false;
        }
    }
    // Match the original coverage producer exactly, including odd edges and
    // its integer rounding. Verify all levels, including the coarse tail.
    for (std::size_t level = 1; level < mips.size(); ++level) {
        const auto& src = mips[level - 1];
        const auto& dst = mips[level];
        for (std::uint32_t y = 0; y < dst.height; ++y) {
            for (std::uint32_t x = 0; x < dst.width; ++x) {
                unsigned sum = 0;
                for (std::uint32_t dy = 0; dy < 2; ++dy) {
                    for (std::uint32_t dx = 0; dx < 2; ++dx) {
                        const auto sx = std::min(src.width - 1, 2 * x + dx);
                        const auto sy = std::min(src.height - 1, 2 * y + dy);
                        sum += bytes[src.offset + (std::size_t(sy) * src.width + sx) * 4];
                    }
                }
                if (bytes[dst.offset + (std::size_t(y) * dst.width + x) * 4] != (sum + 2) / 4)
                    return false;
            }
        }
    }
    return true;
}
} // namespace mgfx
