#include "mgfx/DigitalPanel.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>
#include <vector>

using namespace mgfx;
namespace {
void require(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << "digital panel contract: " << message << '\n';
        std::exit(1);
    }
}

struct AtlasBytes {
    std::vector<std::uint8_t> bytes;
    std::vector<scene::TextureMipSlice> mips;
};

// Independent synthetic coverage glyphs with empty gutters and unused tiles.
AtlasBytes atlasFor(const DigitalPanelDescription& d) {
    AtlasBytes atlas;
    auto width = d.atlasColumns * d.cellPixels;
    auto height = d.atlasRows * d.cellPixels;
    for (std::uint32_t level = 0;; ++level) {
        const auto size = std::size_t(width) * height * 4;
        atlas.mips.push_back({level, width, height, atlas.bytes.size(), size});
        atlas.bytes.resize(atlas.bytes.size() + size, 0);
        if (width == 1 && height == 1) break;
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    for (std::uint32_t i = 0; i < d.glyphCount; ++i) {
        const auto tileX = (i % d.atlasColumns) * d.cellPixels;
        const auto tileY = (i / d.atlasColumns) * d.cellPixels;
        for (std::uint32_t y = d.gutterPixels; y < d.cellPixels - d.gutterPixels; ++y)
            for (std::uint32_t x = d.gutterPixels; x < d.cellPixels - d.gutterPixels; ++x) {
                const auto p = (std::size_t(tileY + y) * atlas.mips[0].width + tileX + x) * 4;
                atlas.bytes[p] = atlas.bytes[p + 1] = atlas.bytes[p + 2] =
                    static_cast<std::uint8_t>((i * 17 + x * 3 + y * 5) % 256);
            }
    }
    for (std::size_t p = 3; p < atlas.bytes.size(); p += 4) atlas.bytes[p] = 255;
    for (std::size_t level = 1; level < atlas.mips.size(); ++level) {
        const auto& src = atlas.mips[level - 1];
        const auto& dst = atlas.mips[level];
        for (std::uint32_t y = 0; y < dst.height; ++y)
            for (std::uint32_t x = 0; x < dst.width; ++x) {
                unsigned sum = 0;
                for (std::uint32_t dy = 0; dy < 2; ++dy)
                    for (std::uint32_t dx = 0; dx < 2; ++dx) {
                        const auto sx = std::min(src.width - 1, 2 * x + dx);
                        const auto sy = std::min(src.height - 1, 2 * y + dy);
                        sum += atlas.bytes[src.offset + (std::size_t(sy) * src.width + sx) * 4];
                    }
                const auto p = dst.offset + (std::size_t(y) * dst.width + x) * 4;
                atlas.bytes[p] = atlas.bytes[p + 1] = atlas.bytes[p + 2] = (sum + 2) / 4;
            }
    }
    return atlas;
}

scene::TexturePayload payload(AtlasBytes atlas, const DigitalPanelDescription& d,
                               scene::TextureSource::Role role = scene::TextureSource::Role::LinearColor,
                               scene::TexturePayloadFormat format = scene::TexturePayloadFormat::Rgba8Unorm) {
    return scene::TexturePayload::fromPreparedMipData(format, role,
        d.atlasColumns * d.cellPixels, d.atlasRows * d.cellPixels,
        std::move(atlas.bytes), std::move(atlas.mips));
}

void setCoverage(AtlasBytes& atlas, std::size_t p, std::uint8_t value) {
    atlas.bytes[p] = atlas.bytes[p + 1] = atlas.bytes[p + 2] = value;
}
} // namespace

int main() {
    DigitalPanelDescription d;
    require(!validDigitalPanelDescription(d), "missing content ID admitted");
    d.contentId=1;
    require(validDigitalPanelDescription(d), "identified description rejected");
    const auto good = atlasFor(d);
    require(validDigitalPanelAtlas(d, payload(good, d)), "valid synthetic atlas rejected");

    // Rectangular power-of-two grids exercise one-dimensional tail mips.
    auto rectangular = d; rectangular.atlasColumns = 2; rectangular.atlasRows = 8;
    require(validDigitalPanelAtlas(rectangular, payload(atlasFor(rectangular), rectangular)),
            "rectangular atlas or edge-clamped tail rejected");

    auto badDescription = d;
    badDescription.atlasColumns = 3;
    require(!validDigitalPanelDescription(badDescription), "non-power-of-two columns admitted");
    badDescription = d; badDescription.gutterPixels = 5;
    require(!validDigitalPanelDescription(badDescription), "non-power-of-two gutter admitted");
    badDescription = d; badDescription.safeMaxLod = 1.5f;
    require(!validDigitalPanelDescription(badDescription), "fractional safe LOD admitted");
    badDescription.safeMaxLod = 3;
    require(!validDigitalPanelDescription(badDescription), "LOD beyond gutter admitted");
    badDescription.safeMaxLod = std::numeric_limits<float>::quiet_NaN();
    require(!validDigitalPanelDescription(badDescription), "NaN LOD admitted");
    badDescription = d; badDescription.foreground.x = std::numeric_limits<float>::infinity();
    require(!validDigitalPanelDescription(badDescription), "infinite color admitted");
    badDescription = d; ++badDescription.glyphCount; badDescription.atlasRows = 2;
    require(!validDigitalPanelDescription(badDescription), "out-of-grid glyph count admitted");

    std::vector<DigitalPanelCell> cells(std::size_t(d.columns) * d.rows);
    require(validDigitalPanelCells(d, cells), "valid cells rejected");
    cells[0].glyphIndex = d.glyphCount;
    require(!validDigitalPanelCells(d, cells), "invalid glyph index admitted");
    cells[0].glyphIndex = 0; cells[0].intensity = std::numeric_limits<float>::quiet_NaN();
    require(!validDigitalPanelCells(d, cells), "NaN intensity admitted");
    cells[0].intensity = 0; cells[0].reserved1 = 1;
    require(!validDigitalPanelCells(d, cells), "reserved bits admitted");
    cells[0].reserved1 = 0; cells.pop_back();
    require(!validDigitalPanelCells(d, cells), "truncated cells admitted");

    auto corrupted = good;
    setCoverage(corrupted, 0, 1); // First tile's base gutter.
    require(!validDigitalPanelAtlas(d, payload(std::move(corrupted), d)), "nonzero gutter admitted");
    corrupted = good;
    const auto unused = (std::size_t(2 * d.cellPixels + d.gutterPixels) * good.mips[0].width + d.gutterPixels) * 4;
    setCoverage(corrupted, unused, 1); // First unused tile, interior.
    require(!validDigitalPanelAtlas(d, payload(std::move(corrupted), d)), "nonzero unused glyph admitted");
    corrupted = good;
    const auto mip = corrupted.mips[1].offset;
    setCoverage(corrupted, mip, static_cast<std::uint8_t>(corrupted.bytes[mip] ^ 1));
    require(!validDigitalPanelAtlas(d, payload(std::move(corrupted), d)), "corrupt mip admitted");
    corrupted = good; corrupted.bytes[1] ^= 1;
    require(!validDigitalPanelAtlas(d, payload(std::move(corrupted), d)), "non-grayscale coverage admitted");
    corrupted = good; corrupted.bytes.back() = 254;
    require(!validDigitalPanelAtlas(d, payload(std::move(corrupted), d)), "non-opaque alpha admitted");
    require(!validDigitalPanelAtlas(d, payload(good, d, scene::TextureSource::Role::Color)),
            "incorrect texture role admitted");
    require(!validDigitalPanelAtlas(d, payload(good, d, scene::TextureSource::Role::LinearColor,
                                             scene::TexturePayloadFormat::Rgba8Srgb)),
            "sRGB format admitted");
    auto different = d; different.atlasColumns = 4;
    require(!validDigitalPanelAtlas(d, payload(atlasFor(different), different)), "wrong extent admitted");

    // Factories reject malformed mip tables before a TexturePayload exists.
    corrupted = good; corrupted.mips.back().size = 0;
    bool rejected = false;
    try { (void)payload(std::move(corrupted), d); } catch (const std::exception&) { rejected = true; }
    require(rejected, "truncated mip metadata admitted");
    auto moved = payload(good, d);
    auto owner = std::move(moved);
    require(!validDigitalPanelAtlas(d, moved) && validDigitalPanelAtlas(d, owner), "moved payload handling");
}
