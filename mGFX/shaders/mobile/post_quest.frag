// shaders/mobile/post_quest.frag — Quest 3 (Adreno 740) lean composition pass.
//
// Selected instead of post.frag on Android by construction capabilities,
// independently of the preset tier. Pipeline:
//   HDR scene (+ analytical sky where coverage < 1) + bloom → exposure →
//   optional FXAA → tonemap → output.
//
// Intentionally ABSENT from this recipe: vignette,
// chromatic aberration, every stylization/effect, SSAO/GTAO, SSR, height fog,
// precipitation, volumetric clouds, depth/normal sampling.
// PostProcessPass refuses unknown/animated packed weather before composition;
// unsupported effects require an independently admitted full recipe.
//
// Interface is a strict subset of post.frag so PostProcessPass descriptor
// layout, push block, UBO uploads and specialization data are unchanged:
//   set0: b0 hdrColor, b1 bloomColor, b4 ViewBlock(prefix), b5 exposure SSBO,
//         b6 settings(prefix: FXAA), b7 atmosphere. b2/b3 stay bound, unread.
//   constant_id 1 = enable_fxaa (same id as post.frag).
// FXAA math is shared with desktop via lib/postfx_fxaa.glsl, not copied.
// See docu/PLAN-QUEST3-MOBILE-HIGH-ROOM01-QUEST-SHADER-VARIANTS-2026-10-21.md.

#version 460
#include "lib/scene_coverage.glsl"

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D hdrColor;
layout(set = 0, binding = 1) uniform sampler2D bloomColor;

// Prefix of mgfx::pbr::PostProcessPushConstantBlock (std430 offsets 0..8).
layout(push_constant, std430) uniform Push {
    float exposure;
    int   curveId;
    float bloomStrength;
} pc;

// Prefix of mgfx::pbr::PostProcessSettingsUBO — only the FXAA block, which
// starts at member index 4 (after four 4-byte ssgi fields).
layout(set = 0, binding = 6, std140) uniform PostProcessSettings {
    float ssgiStrength;
    float ssgiRadius;
    int   ssgiMaxSteps;
    int   ssgiEnabled;
    float fxaaStrength;
    float fxaaEdgeThreshold;
    float fxaaEdgeThresholdMin;
    float fxaaSubpix;
} settings;

// Prefix of mgfx::pbr::ViewBlock up to the sun terms. Layout must match
// post.frag member-for-member.
layout(set = 0, binding = 4, std140) uniform ViewBlock {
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
} view;

layout(set = 0, binding = 5, std430) readonly buffer ExposureBlock {
    float currentExposure;
} exposureData;

layout(set = 0, binding = 7, std140) uniform AtmosphereBlock {
    vec4 horizonTint;   // rgb=tint, a=worldRadiance
    vec4 zenithTint;
    vec4 atmosControl;
    vec4 groundTint;
} atmos;

layout(constant_id = 1) const bool enable_fxaa = false;
layout(constant_id = 68) const bool enable_softwareSrgbEncode = false;

#include "lib/output_encoding.glsl"
#include "lib/atmosphere.glsl"
#include "lib/sky_analytic.glsl"
#include "lib/tonemap.glsl"

vec3 reconstructWorldPosFar(vec2 uv) {
    vec4 wp4 = view.invViewProjection * vec4(uv * 2.0 - 1.0, 1.0, 1.0);
    return wp4.xyz / max(abs(wp4.w), 1e-4) * sign(wp4.w + 1e-4);
}

// Analytical gradient sky + sun disc/halo (no clouds). Consumed by the center
// pixel and by uncovered FXAA neighbours via lib/postfx_fxaa.glsl.
vec3 fxaaBackgroundRadiance(vec2 uv) {
    // A zero packed radiance disables the background, even when the authored
    // tints are nonzero. Match the full compositor before its sky fallback.
    if (atmos.horizonTint.a <= 0.0) return vec3(0.0);
    vec3 viewDir = normalize(reconstructWorldPosFar(uv) - view.eyePosWorld.xyz);
    // This lane packs background sun suppression in groundTint.w; the shared
    // direct-sky helper instead interprets that component as a black sentinel.
    // The full post compositor does not use it, so pass only the ground tint.
    return questSkyRadiance(viewDir, atmos.horizonTint, atmos.zenithTint,
                            vec4(atmos.groundTint.rgb, 0.0),
                            view.sunDirParam, view.sunColorScatter);
}

#include "lib/postfx_fxaa.glsl"

vec3 sanitizeLinear(vec3 c) {
    if (any(isnan(c)) || any(isinf(c))) return vec3(0.0);
    return clamp(c, vec3(0.0), vec3(65504.0));
}

void main() {
    vec4 scene = texture(hdrColor, vUV);
    // Zero-store-depth tiers classify background by scene coverage alpha.
    const bool isSky = scene.a < 0.9999;
    vec3 hdr = isSky ? compositeSceneBackground(scene, fxaaBackgroundRadiance(vUV)) : scene.rgb;

    vec3 bloom = vec3(0.0);
    if (pc.bloomStrength > 0.0) {
        bloom = texture(bloomColor, vUV).rgb * pc.bloomStrength;
    }

    vec3 linear = sanitizeLinear((hdr + bloom) * (pc.exposure * exposureData.currentExposure));

    vec3 mapped;
    if (enable_fxaa && !isSky && settings.fxaaStrength > 0.0) {
        mapped = sanitizeLinear(applyFXAANonSkyWithBloom(
            linear, hdr, vUV, bloom, 1.0 / vec2(textureSize(hdrColor, 0))));
    } else {
        mapped = dispatchTonemap(linear, pc.curveId);
    }
    outColor = vec4(encodePostOutput(mapped, enable_softwareSrgbEncode), 1.0);
}
