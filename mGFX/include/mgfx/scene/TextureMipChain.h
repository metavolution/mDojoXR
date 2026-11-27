#pragma once

#include "mgfx/scene/TextureDecode.h"
#include <array>
#include <vector>

namespace mgfx::scene {

// Tightly packed RGBA8, base level first. At most 32 levels for uint32 extents;
// every offset/size is a multiple of four, including one-pixel levels.
struct Rgba8MipLevel {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::size_t offset = 0;
    std::size_t bytes = 0;
};

struct Rgba8MipLayout {
    std::array<Rgba8MipLevel, 32> levels{};
    std::uint32_t levelCount = 0;
    std::size_t bytes = 0;
};

// Pure admission arithmetic; no decode/allocation. Capacity errors stay visible.
Rgba8MipLayout planRgba8MipChain(std::uint32_t width, std::uint32_t height,
                               bool generateMips, std::size_t maxBytes);

struct Rgba8MipChain {
    Rgba8MipLayout layout;
    std::vector<std::uint8_t> pixels;
};

// Retain source compatibility for the original color-only payload name.
using ColorMipChain = Rgba8MipChain;

// Color-only area reduction. RGB is filtered in linear light (sRGB is decoded
// and re-encoded); alpha is averaged independently. Callers must exclude alpha
// coverage/transparency, normal and packed-data uses. The decoded base remains
// alive while the complete chain is allocated, so reserve BOTH allocations.
ColorMipChain buildColorMipChain(const DecodedImage& base, bool sRGB,
                                std::size_t maxBytes);

// Linear RGB encodes tangent-space directions as 0.5*n+0.5. Each level area
// averages unit input directions and normalizes the result; cancellation uses
// neutral +Z. This direction-only representation does NOT retain unresolved
// normal variance for roughness. Alpha is independently averaged, not interpreted.
// Only exclusively normal-map uses may consume this payload. Same two-allocation
// workspace contract as buildColorMipChain; the base bytes stay unchanged.
Rgba8MipChain buildNormalMipChain(const DecodedImage& base, std::size_t maxBytes);

// Exact additional float workspace for buildNormalMeanMipChain; zero for 1x1.
// Throws on zero dimensions or size overflow; no allocation.
std::size_t normalMeanScratchBytes(std::uint32_t width, std::uint32_t height);

// Linear RGB stores the unnormalized mean of UNIT tangent-space normals.
// Base directions are normalized/re-encoded; alpha stays independent/unused.
// Lower levels retain floating means before encoding, including cancellation.
// Bind only with the explicit Rgba8Mean material interpretation. In addition to
// decoded base + packed output, reserve normalMeanScratchBytes(width,height).
Rgba8MipChain buildNormalMeanMipChain(const DecodedImage& base,
                                     std::size_t maxBytes, std::size_t maxScratchBytes);

// Independent linear scalar channels; no color transfer, coverage correction,
// direction normalization or roughness interpretation. Base bytes stay unchanged.
Rgba8MipChain buildScalarMipChain(const DecodedImage& base, std::size_t maxBytes);

// Additional float workspace for buildGreenRoughnessMipChain; zero for 1x1.
// Throws on zero dimensions/overflow; reserve with decoded base + packed output.
std::size_t roughnessMipScratchBytes(std::uint32_t width, std::uint32_t height);

// G is perceptual GGX roughness: lower levels encode sqrt(E[G*G]), preserving
// mean GGX alpha rather than averaging perceptual roughness. R/B/A are independent
// linear scalars (e.g. AO/metallic/unused alpha). Floating squared moments survive
// successive reductions; base bytes stay unchanged. ALL image uses must agree on
// this channel meaning. This is an optical approximation, not exact BRDF filtering.
Rgba8MipChain buildGreenRoughnessMipChain(const DecodedImage& base,
                                         std::size_t maxBytes, std::size_t maxScratchBytes);

} // namespace mgfx::scene
