// Shared descriptor/inline entry body; direct output math stays in fragments.
// Color/emissive/tonemap/dither ALU uses mediump (RelaxedPrecision FP16);
// UVs and screen coordinates remain highp.
layout(early_fragment_tests) in;
layout(location = 0) in vec4 vColorEmission;
layout(location = 0) out mediump vec4 outColor;

// Canonical ViewBlock prefix through presentParams (pbr::ViewBlock).
layout(set = 0, binding = 2, std140) uniform ViewBlock {
    mat4 viewProjection;
    mat4 lightSpaceMatrices[3];
    mat4 shadowLightMatrices[4];
    vec4 cascadeSplits;
    vec4 eyePosWorld;
    vec4 shadowAtlasParams;
    mat4 invViewProjection;
    vec4 volParams;
    vec4 volTint;
    vec4 sunDirParam;
    vec4 sunColorScatter;
    vec4 weatherParams;
    vec4 windParams;
    mat4 prevViewProjection;
    vec4 jitterParams;
    vec4 presentParams;
} view;


#include "lib/unlit_push.glsl"
#if defined(MGFX_MESH_DOMAIN_ARRAY) && MGFX_MESH_DOMAIN_ARRAY
struct UnlitDomainSliceScalars {
    vec4 baseColorFactor;
    vec4 mraoUnlit;
    vec4 emissive;
    vec4 normalAlphaIor;
    vec4 specularColorClearcoat;
    vec4 ccSheenAniso;
    vec4 sheenColorRoughness;
    vec4 iridescence;
    vec4 transmissionVolume;
    vec4 attenuationColor;
    vec4 waterScatter;
    vec4 waterOptics;
};
layout(set = 1, binding = 0, std140) uniform MaterialScalarsArray {
    UnlitDomainSliceScalars slices[32];
} matArray_;
uint directUnlitSliceIndex() { return clamp(vDomainSlice, 0u, 31u); }
vec4 directUnlitBaseColorFactor() { return matArray_.slices[directUnlitSliceIndex()].baseColorFactor; }
vec4 directUnlitEmissive() { return matArray_.slices[directUnlitSliceIndex()].emissive; }
#else
#include "lib/unlit_material.glsl"
#endif

#include "lib/tonemap.glsl"
#include "lib/present_direct.glsl"

void main() {
    mediump vec4 materialBaseColor = directUnlitBaseColorFactor();
    mediump vec4 materialEmissive = directUnlitEmissive();
    mediump vec3 color = materialBaseColor.rgb * vColorEmission.rgb;
    mediump float emissiveMask = 1.0;
#ifdef MGFX_TEXTURED_UNLIT_MATERIAL
    // In VK_FORMAT_R8G8B8A8_SRGB, .rgb is hardware sRGB-decoded while .a is
    // strictly linear [0, 1]. Multiplying materialEmissive by tex.a unlocks
    // single-fetch glowing circuits/mycelium on TexturedUnlit while staying
    // bit-identical on legacy opaque tiles (tex.a == 1.0).
#if defined(MGFX_MESH_DOMAIN_ARRAY) && MGFX_MESH_DOMAIN_ARRAY
    mediump vec4 tex = texture(albedoArraySampler,
                               vec3(vUV, matArray_.slices[directUnlitSliceIndex()].waterScatter.x));
#else
    mediump vec4 tex = texture(albedoSampler, vUV);
#endif
    color *= tex.rgb;
    emissiveMask = tex.a;
#endif
#ifndef MGFX_INLINE_UNLIT_MATERIAL
    if ((pc.featureFlags & 64u) != 0u) {
        mediump float extraMask = max(pc.extraData.w, 0.0);
        emissiveMask *= extraMask;
    }
#ifdef MGFX_TEXTURED_UNLIT_MATERIAL
    if ((pc.featureFlags & 4096u) != 0u) {
        // Keep phase coordinate in default/highp FP32 before mediump envelope.
        float solitonDelta = fract(vUV.y - pc.extraData.x + 0.5) - 0.5;
        mediump float solitonEnv = exp(-solitonDelta * solitonDelta * max(pc.extraData.z, 0.0));
        mediump float solitonAmp = pc.extraData.y;
        emissiveMask *= max(1.0 + solitonAmp * (2.0 * solitonEnv - 0.35), 0.05);
    }
#endif
#endif
    mediump float instEmissive = clamp(vColorEmission.w, 0.0, 16.0);
    color += materialEmissive.rgb * max(materialEmissive.w, 0.0) * emissiveMask
           + vColorEmission.rgb * instEmissive;
    // Same pre-exposure HDR guard/clamp as the general unlit branch.
    if (any(isnan(color)) || any(isinf(color))) color = vec3(0.0);
    color = clamp(color, vec3(0.0), vec3(65504.0));
    outColor = vec4(presentDirect(color, view.presentParams, gl_FragCoord.xy), 1.0);
}
