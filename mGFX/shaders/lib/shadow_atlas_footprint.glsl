#ifndef MGFX_SHADOW_ATLAS_FOOTPRINT_GLSL
#define MGFX_SHADOW_ATLAS_FOOTPRINT_GLSL

// ShadowPass renders four integer-sized quadrants, each floor(extent / 2).
// Map into their texel centers: a linear sampler at the tile edge otherwise
// interpolates depth from a different light. An odd trailing row/column is
// unused by the raster pass and must not become part of the sampled tile.
struct ShadowAtlasTileFootprint {
    vec2 uv;
    vec2 minimum;
    vec2 maximum;
    bool valid;
};

ShadowAtlasTileFootprint shadowAtlasTileFootprint(ivec2 extent, uint tile, vec2 localUV) {
    ShadowAtlasTileFootprint result;
    result.uv = vec2(0.0);
    result.minimum = vec2(0.0);
    result.maximum = vec2(0.0);
    result.valid = tile < 4u && all(greaterThanEqual(extent, ivec2(2)));
    if (!result.valid) return result;
    ivec2 tileExtent = extent / 2;
    ivec2 origin = ivec2(int(tile & 1u), int(tile >> 1u)) * tileExtent;
    vec2 invExtent = 1.0 / vec2(extent);
    result.minimum = (vec2(origin) + vec2(0.5)) * invExtent;
    result.maximum = (vec2(origin + tileExtent) - vec2(0.5)) * invExtent;
    vec2 uv = (vec2(origin) + localUV * vec2(tileExtent)) * invExtent;
    result.uv = clamp(uv, result.minimum, result.maximum);
    return result;
}

vec2 shadowAtlasTileTap(ShadowAtlasTileFootprint tile, vec2 delta) {
    return clamp(tile.uv + delta, tile.minimum, tile.maximum);
}
#endif
