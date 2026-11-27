// shaders/lib/present_direct.glsl — display output stage for the direct-forward
// presentation path (no composition pass).
//
// Applied in mesh.frag under MGFX_MESH_DIRECT_OUTPUT (and by any other scene-pass
// shader that writes straight into the eye image). Equivalent to the lean
// composition pass minus everything Quest never uses:
//   linear HDR → fixed exposure → tonemap curve → dither → [0,1]
// The swapchain is *_SRGB, so the hardware encodes after this stage exactly as
// it does for post_quest.frag. Requires lib/tonemap.glsl (dispatchTonemap).
//
// presentParams (ViewBlock tail): x=exposure, y=curve id, z=dither amplitude in
// normalized display-code units (1/255 = one 8-bit code, 0 = off), w=reserved.
// See mgfx::pbr::ViewBlock. Engine normalizes once; do not divide again here.
#ifndef MGFX_SHADERS_LIB_PRESENT_DIRECT_GLSL
#define MGFX_SHADERS_LIB_PRESENT_DIRECT_GLSL

// Engine-owned direct pipelines specialize this from the accepted generation.
// ID0 remains mesh coverage. Standalone callers may leave the negative default
// to select a curve from ViewBlock at runtime, preserving that explicit mode.
layout(constant_id = 1) const int kPresentTonemapCurve = -1;

// Interleaved gradient noise (Jimenez 2014): one dot + two fracts, no texture.
// Keep fragCoord default/highp so screen-space noise coordinates never quantize in FP16.
float presentDirectNoise(vec2 fragCoord) {
    return fract(52.9829189 * fract(dot(fragCoord, vec2(0.06711056, 0.00583715))));
}

mediump vec3 presentDirect(mediump vec3 linearHdr, mediump vec4 presentParams, vec2 fragCoord) {
#if defined(MGFX_MESH_DIRECT_OUTPUT) && MGFX_MESH_DIRECT_OUTPUT
    mediump vec3 lin = max(linearHdr * presentParams.x, vec3(0.0));
#else
    mediump vec3 lin = linearHdr * presentParams.x;
    if (any(isnan(lin)) || any(isinf(lin))) lin = vec3(0.0);
#endif
    int curveId = kPresentTonemapCurve >= 0
        ? kPresentTonemapCurve : int(presentParams.y + 0.5);
    mediump vec3 mapped = clamp(dispatchTonemap(lin, curveId),
                                vec3(0.0), vec3(1.0));
    if (presentParams.z > 0.0) {
        // The framebuffer applies the sRGB encode after this stage, so a flat
        // linear offset would be up to 12.9x too strong in the darks. Scale by
        // the inverse local encode slope:
        //   1 / min(0.43961 * x^(-7/12), 12.92) == max(1/12.92, 2.27474 * x^(7/12))
        // Using hardware sqrt(x) polynomial (< 0.015 LSB error, zero pow/div SFU ops).
        mediump vec3 s        = sqrt(max(mapped, vec3(0.0)));
        mediump vec3 invSlope = max(vec3(1.0 / 12.92), s * (vec3(1.68) + vec3(0.595) * s));
        mediump float n       = presentDirectNoise(fragCoord) - 0.5;
        mapped                = clamp(mapped + (n * presentParams.z) * invSlope,
                                      vec3(0.0), vec3(1.0));
    }
    return mapped;
}

#endif  // MGFX_SHADERS_LIB_PRESENT_DIRECT_GLSL
