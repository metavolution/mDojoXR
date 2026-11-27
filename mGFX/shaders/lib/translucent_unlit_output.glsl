// Shared descriptor/inline entry body; direct output math stays in fragments.
layout(location = 0) in vec4 vColor;
layout(location = 1) in float vInstEmission;
layout(location = 0) out vec4 outColor;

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

#include "lib/unlit_material.glsl"

#include "lib/tonemap.glsl"
#include "lib/present_direct.glsl"

void main() {
    vec4 materialBaseColor = directUnlitBaseColorFactor();
    vec4 materialEmissive = directUnlitEmissive();
    vec3 color = materialBaseColor.rgb * vColor.rgb;
    float emissiveStr = max(materialEmissive.w, 0.0);
#ifndef MGFX_INLINE_UNLIT_MATERIAL
    if ((pc.featureFlags & 64u) != 0u) {
        emissiveStr *= max(pc.extraData.w, 0.0);
    }
#endif
    color += materialEmissive.rgb * emissiveStr
           + vColor.rgb * clamp(vInstEmission, 0.0, 16.0);
    // Same pre-exposure HDR guard/clamp as the general unlit branch.
    if (any(isnan(color)) || any(isinf(color))) color = vec3(0.0);
    color = clamp(color, vec3(0.0), vec3(65504.0));
    float alpha = clamp(materialBaseColor.a * vColor.a, 0.0, 1.0);
    outColor = vec4(presentDirect(color, view.presentParams, gl_FragCoord.xy), alpha);
}
