#include "mgfx/DigitalPanel.h"
#include "mgfx/scene/TextureContentFacts.h"
#include "mgfx/scene/TexturePayload.h"

#include <algorithm>
#include <cassert>
#include <stdexcept>
#include <utility>
#include <vector>

// This fixture supplies owned bytes directly and never creates stb allocations.
void mgfx::scene::DecodedImage::Deleter::operator()(std::uint8_t* p) const noexcept {
    assert(!stbiAllocated);
    delete[] p;
}

int main() {
    using namespace mgfx::scene;
    DecodedImage decoded;
    decoded.width = 7;
    decoded.height = 3;
    decoded.ok = true;
    decoded.pixels.reset(new std::uint8_t[7 * 3 * 4]);
    for (std::size_t i = 0; i < 7 * 3 * 4; ++i) decoded.pixels[i] = i;

    TextureSource source;
    source.mip = TextureSource::MipFilter::Disabled;
    auto base = TexturePayload::fromDecodedRgba8(decoded, source);
    assert(validateTexturePayload(base).ok && base.mipLevels() == 1);
    assert(base.bytes().size() == 7 * 3 * 4);
    assert(std::equal(base.bytes().begin(), base.bytes().end(), decoded.pixels.get()));
    assert(texturePayloadSupportsMipFilter(base, TextureSource::MipFilter::Disabled));
    assert(!texturePayloadSupportsMipFilter(base, TextureSource::MipFilter::Linear));
    assert(!texturePayloadSupportsMipFilter(base, TextureSource::MipFilter::Nearest));

    source.mip = TextureSource::MipFilter::Nearest;
    auto full = TexturePayload::fromDecodedRgba8(decoded, source);
    assert(validateTexturePayload(full).ok && full.mipLevels() == 3);
    assert(full.bytes().size() == 7 * 3 * 4 + 3 * 4 + 4);
    assert(std::equal(base.bytes().begin(), base.bytes().end(), full.bytes().begin()));
    assert(texturePayloadSupportsMipFilter(full, TextureSource::MipFilter::Nearest));
    assert(texturePayloadSupportsMipFilter(full, TextureSource::MipFilter::Disabled));
    assert(!texturePayloadSupportsMipFilter(full, static_cast<TextureSource::MipFilter>(-1)));
    assert(!texturePayloadSupportsMipFilter(full, static_cast<TextureSource::MipFilter>(3)));
    assert(base.contentSha256() != full.contentSha256());

    bool rejectedPartial = false;
    try {
        std::vector<TextureMipSlice> mips(full.mips().begin(), full.mips().begin() + 2);
        std::vector<std::uint8_t> bytes(full.bytes().begin(),
                                        full.bytes().begin() + mips.back().offset + mips.back().size);
        (void)TexturePayload::fromPreparedMipData(full.format(), full.role(), full.width(),
                                                  full.height(), std::move(bytes), std::move(mips));
    } catch (const std::invalid_argument&) { rejectedPartial = true; }
    assert(rejectedPartial);

    TextureContentRecord record;
    std::fill(record.sha256.begin(), record.sha256.end(), 'a');
    record.width = 7; record.height = 3; record.role = 0;
    record.format = VK_FORMAT_R8G8B8A8_SRGB;
    record.mipLevels = 1; record.byteCount = base.bytes().size();
    assert(record.valid());
    record.mipLevels = 3; record.byteCount = full.bytes().size();
    assert(record.valid());
    record.mipLevels = 2; record.byteCount = 7 * 3 * 4 + 3 * 4;
    assert(!record.valid());
    record.mipLevels = 1; record.byteCount = 83;
    assert(!record.valid());

    decoded.width = decoded.height = 1;
    auto one = TexturePayload::fromDecodedRgba8(decoded, source);
    assert(one.mipLevels() == 1);
    assert(texturePayloadSupportsMipFilter(one, TextureSource::MipFilter::Linear));

    mgfx::DigitalPanelDescription panel;
    panel.contentId = 1;
    panel.atlasColumns = panel.atlasRows = panel.glyphCount = 1;
    DecodedImage atlas;
    atlas.width = atlas.height = panel.cellPixels;
    atlas.ok = true;
    const std::size_t atlasBytes = std::size_t(atlas.width) * atlas.height * 4;
    atlas.pixels.reset(new std::uint8_t[atlasBytes]{});
    for (std::size_t i = 3; i < atlasBytes; i += 4) atlas.pixels[i] = 255;
    TextureSource atlasSource;
    atlasSource.sRGB = false;
    atlasSource.role = TextureSource::Role::LinearColor;
    atlasSource.mip = TextureSource::MipFilter::Disabled;
    auto incompleteAtlas = TexturePayload::fromDecodedRgba8(atlas, atlasSource);
    assert(!mgfx::validDigitalPanelAtlas(panel, incompleteAtlas));
    atlasSource.mip = TextureSource::MipFilter::Linear;
    auto completeAtlas = TexturePayload::fromDecodedRgba8(atlas, atlasSource);
    assert(mgfx::validDigitalPanelAtlas(panel, completeAtlas));
    auto movedAtlas = std::move(incompleteAtlas);
    assert(texturePayloadSupportsMipFilter(movedAtlas, TextureSource::MipFilter::Disabled));
    assert(!texturePayloadSupportsMipFilter(incompleteAtlas, TextureSource::MipFilter::Disabled));
}
