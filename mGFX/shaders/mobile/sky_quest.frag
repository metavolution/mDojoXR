// shaders/mobile/sky_quest.frag — scene-pass analytic sky (Quest 3).
//
// Replaces the post-pass coverage-alpha sky decision for paths with no
// composition pass (direct-forward) and for B10G11R11 HDR targets (no alpha).
// Radiance comes from lib/sky_analytic.glsl, shared with post_quest.frag.
//
// Descriptor interface = the scene view set (set 0), same bindings as mesh.frag:
//   binding 0 AtmosphereBlock, binding 2 full ViewBlock (816 bytes).
// Base output is scene-linear radiance, alpha 1. DIRECT applies the same
// fixed exposure/tonemap/dither as mesh before the attachment's sRGB encoding.
//!variant MGFX_SKY_DIRECT_OUTPUT=1
#version 460
#extension GL_EXT_multiview : enable
#include "lib/atmosphere.glsl"
#include "lib/sky_analytic.glsl"

#ifndef MGFX_SKY_DIRECT_OUTPUT
#define MGFX_SKY_DIRECT_OUTPUT 0
#endif
#if MGFX_SKY_DIRECT_OUTPUT
#include "lib/tonemap.glsl"
#include "lib/present_direct.glsl"
#endif

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0, std140) uniform AtmosphereBlock {
    vec4 horizonTint;   // rgb=tint, a=worldRadiance
    vec4 zenithTint;
    vec4 atmosControl;
    vec4 groundTint;
} atmos;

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
    vec4 gustParams;
    vec4 previousWindParams;
    vec4 previousGustParams;
    vec4 stage1KeyDirValid;
    vec4 stage1KeyColor;
    vec4 stage1FillDir;
    vec4 stage1FillColor;
    mat4 rightViewProjection;
    mat4 rightInvViewProjection;
    vec4 rightEyePosWorld;
} view;

void main() {
    mat4 activeInvVP = (gl_ViewIndex != 0) ? view.rightInvViewProjection : view.invViewProjection;
    vec3 activeEyePos = (gl_ViewIndex != 0) ? view.rightEyePosWorld.xyz : view.eyePosWorld.xyz;
    vec4 wp4 = activeInvVP * vec4(vUV * 2.0 - 1.0, 1.0, 1.0);
    vec3 wp  = wp4.xyz / max(abs(wp4.w), 1e-4) * sign(wp4.w + 1e-4);
    vec3 viewDir = normalize(wp - activeEyePos);
    vec3 radiance = questSkyRadiance(viewDir, atmos.horizonTint, atmos.zenithTint,
                                    atmos.groundTint, view.sunDirParam, view.sunColorScatter);
#if MGFX_SKY_DIRECT_OUTPUT
    radiance = presentDirect(radiance, view.presentParams, gl_FragCoord.xy);
#endif
    outColor = vec4(radiance, 1.0);
}
