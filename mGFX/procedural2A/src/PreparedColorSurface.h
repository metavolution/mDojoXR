#pragma once

// Private cold-path helper for the newer static room compilers. The caller
// owns the palette, seed and pixel equations; this only admits and packages
// an RGBA8 colour tile with its complete immutable mip chain.
#include "mgfx/procedural2A/Types.h"
#include "mgfx/scene/TexturePayload.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace mgfx::proc2a::detail {

inline float linearToSrgb(float x) {
    x=std::clamp(x,0.f,1.f);
    return x<=.0031308f ? 12.92f*x : 1.055f*std::pow(x,1.f/2.4f)-.055f;
}

class PreparedColorSurface {
    std::uint64_t mipBytes=0;
    const std::uint32_t expectedEdge;
    bool published=false;

public:
    // Callers fill pixels only; shape is checked again before preparation.
    scene::DecodedImage image;

    PreparedColorSurface(std::uint32_t edge, WorkBudget& w, const Report& report,
                         std::string_view budgetError) : expectedEdge(edge) {
        constexpr auto max=std::numeric_limits<std::uint64_t>::max();
        // Check each multiplication and addition before charging the budget;
        // the sum is the exact RGBA8 footprint of a full square mip chain.
        if(!edge || w.limits.textureEdge<edge) fail(ErrorCode::Budget,budgetError);
        std::uint64_t base=0;
        for(std::uint64_t n=edge;;n=std::max<std::uint64_t>(1,n/2)) {
            if(n>max/n || n*n>max/4) fail(ErrorCode::Budget,budgetError);
            const auto levelBytes=n*n*4;
            if(levelBytes>max-mipBytes) fail(ErrorCode::Budget,budgetError);
            mipBytes+=levelBytes;
            if(n==edge) base=levelBytes;
            if(n==1) break;
        }
        if(base>(max-1024)/4 ||
           base>std::numeric_limits<std::size_t>::max() ||
           mipBytes>std::numeric_limits<std::size_t>::max() ||
           report.textureBytes>w.limits.textureBytes ||
           mipBytes>w.limits.textureBytes-report.textureBytes)
            fail(ErrorCode::Budget,budgetError);
        // Preserve the existing conservative scratch charge and work units.
        w.allocate(base*4+1024);
        w.spend(base*2);
        image.width=edge; image.height=edge; image.ok=true;
        image.pixels=scene::DecodedImage::pixels_type(new std::uint8_t[static_cast<std::size_t>(base)], scene::DecodedImage::Deleter{false});
    }

    scene::TextureSource finish(WorkBudget& w, Report& report,
                                std::string_view budgetError,
                                std::string_view invalidError) {
        if(published || !image.ok || !image.pixels ||
           image.width!=expectedEdge || image.height!=expectedEdge)
            fail(ErrorCode::Geometry,invalidError);
        scene::TextureSource source; source.role=scene::TextureSource::Role::Color; source.sRGB=true;
        auto payload=scene::TexturePayload::fromDecodedRgba8(image,source);
        if(!scene::validateTexturePayload(payload).ok || !payload.sourceDecodeSucceeded() ||
           payload.format()!=scene::TexturePayloadFormat::Rgba8Srgb ||
           payload.role()!=scene::TextureSource::Role::Color ||
           payload.width()!=expectedEdge || payload.height()!=expectedEdge ||
           payload.bytes().size()!=mipBytes || payload.contentSha256().empty())
            fail(ErrorCode::Geometry,invalidError);
        if(report.textureBytes>w.limits.textureBytes ||
           mipBytes>w.limits.textureBytes-report.textureBytes)
            fail(ErrorCode::Budget,budgetError);
        source.verifiedContentSha256=std::string(payload.contentSha256());
        source.preparedPayload=std::make_shared<const scene::TexturePayload>(std::move(payload));
        // Publish only after the payload and its immutable owner are complete.
        report.textureSha256.emplace_back(source.verifiedContentSha256);
        report.textureBytes+=mipBytes;
        published=true;
        return source;
    }
};

} // namespace mgfx::proc2a::detail
