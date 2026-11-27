// Scene HDR stores premultiplied accumulated RGB and coverage A over clear 0.
// Individual translucent fragments still supply straight RGB to fixed blending.
#ifndef MGFX_SCENE_COVERAGE_GLSL
#define MGFX_SCENE_COVERAGE_GLSL

float resolveSceneCoverage(float surfaceAlpha, bool translucent) {
    // Call after alpha-mask rejection: surviving mask/opaque samples cover fully.
    return translucent ? clamp(surfaceAlpha, 0.0, 1.0) : 1.0;
}

// Mip-compensated alpha-mask cutoff: box-filtered alpha mipmaps on botanical
// leaf/fern masks lose high-frequency coverage at distance, causing silhouette
// thinning and shadow breakup on mid-to-far foliage. Scale the cutoff down
// boundedly with UV derivative footprint (fwidth(uv)) without extra texture
// fetches or MSAA alpha-to-coverage state changes.
float resolveMipCompensatedAlphaCutoff(float alphaCutoff, vec2 uv) {
    // [2,3] encodes a fixed cutoff for mips that already preserve coverage.
    if (alphaCutoff >= 2.0) return alphaCutoff - 2.0;
    vec2 uvDeriv = fwidth(uv);
    if (any(isnan(uvDeriv)) || any(isinf(uvDeriv))) {
        return alphaCutoff;
    }
    float mipFactor = clamp(1.0 - max(uvDeriv.x, uvDeriv.y) * 6.0, 0.65, 1.0);
    return alphaCutoff * mipFactor;
}

vec3 compositeSceneBackground(vec4 sceneSample, vec3 background) {
    return sceneSample.rgb + background * (1.0 - clamp(sceneSample.a, 0.0, 1.0));
}

#endif
