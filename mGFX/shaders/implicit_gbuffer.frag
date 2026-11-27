// shaders/implicit_gbuffer.frag — Dedicated Implicit G-Buffer Injection fragment shader.
//
// Segregated from mesh.frag so `OpExecutionMode DepthReplacing` (writing gl_FragDepth)
// is strictly isolated to OpenCL raymarch G-buffer injection draws
// (`pbr::RenderMode::ImplicitGBufferInjection`) and never disables Hardware Early-Z
// or ZCULL on ordinary opaque or translucent surface pipelines.

#version 460
#extension GL_GOOGLE_include_directive : require
#include "lib/mesh_visibility.glsl"

//!variant MGFX_MESH_WRITE_NORMAL_GBUFFER=0
//!variant MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_WRITE_VELOCITY=1
//!variant MGFX_MESH_STABLE_BASE=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_NORMAL_GBUFFER=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_WRITE_VELOCITY=1

#define EPS 1e-4

#ifndef MGFX_MESH_WRITE_NORMAL_GBUFFER
#define MGFX_MESH_WRITE_NORMAL_GBUFFER 1
#endif
#ifndef MGFX_MESH_WRITE_VELOCITY
#define MGFX_MESH_WRITE_VELOCITY MGFX_MESH_WRITE_NORMAL_GBUFFER
#endif
#ifndef MGFX_MESH_STABLE_BASE
#define MGFX_MESH_STABLE_BASE 0
#endif

layout(location = 0) in vec3  vWorldPos;
layout(location = 1) in vec3  vWorldNormal;
layout(location = 2) in vec2  vUV;
layout(location = 3) in vec4  vColor;
layout(location = 4) in vec4  vTangent;
layout(location = 6) in vec4  vPbrOverride;
layout(location = 7) in vec4  vClipPos;
#if !MGFX_MESH_STABLE_BASE
layout(location = 5) in float vViewSpaceDist;
#endif
#if MGFX_MESH_WRITE_VELOCITY
layout(location = 8) in vec4  vPrevClipPos;
#endif
#if !MGFX_MESH_STABLE_BASE
layout(location = 9) in float vReliefCurvature;
#endif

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
} view;

layout(set = 1, binding = 0, std140) uniform MaterialScalars {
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
} mat_;

layout(set = 1, binding = 1) uniform sampler2D albedoSampler;
layout(set = 1, binding = 2) uniform sampler2D normalSampler;
layout(set = 1, binding = 3) uniform sampler2D metallicRoughnessSampler;
layout(set = 1, binding = 5) uniform sampler2D occlusionSampler;

layout(push_constant, std430) uniform Push {
    mat4 modelMatrix;
    vec4 baseColor;
    uint renderMode;
    uint shadowCascadeIdx;
    uint shadowMatrixSpace;
    uint featureFlags;
    vec4 extraData;
} pc;

layout(location = 0) out vec4 outColor;
#if MGFX_MESH_WRITE_NORMAL_GBUFFER
layout(location = 1) out vec4 outNormal;
#endif
#if MGFX_MESH_WRITE_VELOCITY
layout(location = 1 + MGFX_MESH_WRITE_NORMAL_GBUFFER) out vec2 outVelocity;
#endif

vec3 safeNormalizeOr(vec3 v, vec3 fallback) {
    if (any(isnan(v)) || any(isinf(v))) return fallback;
    float len2 = dot(v, v);
    return (len2 > EPS * EPS) ? v * inversesqrt(len2) : fallback;
}

vec3 sanitizeHdr(vec3 c) {
    if (any(isnan(c)) || any(isinf(c))) return vec3(0.0);
    return clamp(c, vec3(0.0), vec3(65504.0));
}

float normalDerivativeVariance(vec3 n) {
    vec3 dx = dFdx(n);
    vec3 dy = dFdy(n);
    if (any(isnan(dx)) || any(isinf(dx)) || any(isnan(dy)) || any(isinf(dy))) {
        return 0.0;
    }
    return clamp(0.5 * (dot(dx, dx) + dot(dy, dy)), 0.0, 0.5);
}

float roughnessWithNormalAA(vec3 n, float perceptualRoughness) {
    float r = clamp(perceptualRoughness, 0.04, 1.0);
    float alpha = r * r;
    float aaAlpha2 = clamp(alpha * alpha + clamp(normalDerivativeVariance(n), 0.0, 0.5),
                           alpha * alpha, 1.0);
    return clamp(sqrt(sqrt(aaAlpha2)), r, 1.0);
}

void main() {
    // OpenCL implicit raymarching G-buffer bindings:
    //   albedo    = linear HDR/SDR color
    //   occlusion = linear ray hit distance (R32)
    //   normal    = world normal encoded as N * 0.5 + 0.5
    //   mrao      = producer-authored screen-space velocity (R32G32)
    vec4 sampled = texture(albedoSampler, vUV);
    vec3 baseAlbedo = sampled.rgb * mat_.baseColorFactor.rgb * vColor.rgb;
    float baseAlpha = ((pc.featureFlags & 16384u) != 0u)
        ? clamp(sampled.a * mat_.baseColorFactor.a * vColor.a, 0.0, 1.0)
        : 1.0;
    outColor = vec4(sanitizeHdr(baseAlbedo), baseAlpha);

    float hitDist = texture(occlusionSampler, vUV).r;
    vec2 ndc = vUV * 2.0 - 1.0;
    vec4 target = view.invViewProjection * vec4(ndc.x, ndc.y, 1.0, 1.0);
    vec3 rayDir = safeNormalizeOr(target.xyz / max(abs(target.w), EPS) * sign(target.w == 0.0 ? 1.0 : target.w)
                                  - view.eyePosWorld.xyz,
                                  vec3(0.0, 0.0, -1.0));
    vec3 hitPos = view.eyePosWorld.xyz + rayDir * hitDist;
    // The hit depth replaces the proxy mesh's interpolated depth. Carry the
    // same authored far-visibility policy through this second projection.
    vec4 clipPos = applyMeshVisibility(view.viewProjection * vec4(hitPos, 1.0),
                                       pc.featureFlags);
    gl_FragDepth = clamp(clipPos.z / max(clipPos.w, EPS), 0.0, 1.0);

#if MGFX_MESH_WRITE_NORMAL_GBUFFER
    vec3 rawNormal = texture(normalSampler, vUV).xyz;
    vec3 injectedNormal = safeNormalizeOr(rawNormal * 2.0 - 1.0,
                                          safeNormalizeOr(vWorldNormal, vec3(0.0, 1.0, 0.0)));
    outNormal = vec4(injectedNormal, roughnessWithNormalAA(injectedNormal, mat_.mraoUnlit.y));
#endif

#if MGFX_MESH_WRITE_VELOCITY
    outVelocity = texture(metallicRoughnessSampler, vUV).xy;
#endif
}
