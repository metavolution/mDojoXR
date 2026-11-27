// shaders/mesh.frag — Modularized PBR + Direct-Forward fragment shader.
//
// Implements Cook-Torrance specular (D_GGX + Smith-correlated visibility +
// Schlick Fresnel) plus KHR extensions (clearcoat, sheen, iridescence,
// anisotropy, transmission/volume) and Stage-1/2/3 lighting ladders.
// Modular kernels live in shaders/lib/mesh_{material_eval,stage1_studio,
// stage3_clustered,refraction_volume}.glsl.
//
// Render-mode ladder (`pc.renderMode`):
//   1 = DiffuseOnly       (flat N·L + ambient, return early)
//   2 = Unlit             (base color only)
//   0 = Full              (full Cook-Torrance + KHR)

#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_multiview : enable
precision highp float;
precision highp int;

// Build variants (see mGFX/CMakeLists.txt shader loop + vk::shaderVariantPath):
//!variant MGFX_MESH_WRITE_NORMAL_GBUFFER=0
//!variant MGFX_MESH_STABLE_BASE=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_NORMAL_GBUFFER=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=1 MGFX_MESH_WRITE_NORMAL_GBUFFER=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=1 MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_DIRECT_OUTPUT=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_WRITE_NORMAL_GBUFFER=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_WRITE_NORMAL_GBUFFER=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=1 MGFX_MESH_WRITE_NORMAL_GBUFFER=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_PROBE=2
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_PROBE=2 MGFX_MESH_WRITE_NORMAL_GBUFFER=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=2
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=2 MGFX_MESH_WRITE_NORMAL_GBUFFER=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=3
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=3 MGFX_MESH_WRITE_NORMAL_GBUFFER=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=3
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=3 MGFX_MESH_WRITE_NORMAL_GBUFFER=0

// Bounded Core-PBR family.
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=1 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=1 MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=1 MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_CORE_MATERIAL=1 MGFX_MESH_DIRECT_OUTPUT=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=1 MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_CORE_MATERIAL=1 MGFX_MESH_DIRECT_OUTPUT=1 MGFX_MESH_ARRAY_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=1 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=1 MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_PROBE=2 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_PROBE=2 MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=2 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=2 MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=3 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=3 MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=3 MGFX_MESH_CORE_MATERIAL=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=3 MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_CORE_MATERIAL=1

// Reflection fallback: late plane/cutout clipping for devices without clip distance.
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=1 MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_REFLECTION_FRAGMENT_CLIP=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=3 MGFX_MESH_WRITE_NORMAL_GBUFFER=0 MGFX_MESH_REFLECTION_FRAGMENT_CLIP=1

// Normal-only surface recipes (no velocity attachment).
//!variant MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=1 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=1 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_PROBE=2 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=2 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=3 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=3 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_CORE_MATERIAL=1 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=1 MGFX_MESH_CORE_MATERIAL=1 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_CORE_MATERIAL=1 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_CORE_MATERIAL=1 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=1 MGFX_MESH_CORE_MATERIAL=1 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_PROBE=2 MGFX_MESH_CORE_MATERIAL=1 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=2 MGFX_MESH_CORE_MATERIAL=1 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2 MGFX_MESH_AMBIENT_STAGE=1 MGFX_MESH_AMBIENT_PROBE=3 MGFX_MESH_CORE_MATERIAL=1 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=3 MGFX_MESH_CORE_MATERIAL=1 MGFX_MESH_WRITE_VELOCITY=0

#define M_PI 3.14159265359
#define EPS  1e-4

#ifndef MGFX_MESH_ALPHA_MASK
#define MGFX_MESH_ALPHA_MASK 0
#endif
#ifndef MGFX_MESH_REFLECTION_FRAGMENT_CLIP
#define MGFX_MESH_REFLECTION_FRAGMENT_CLIP 0
#endif
// The reflection fallback must clip both solid and cutout geometry late.
// Its dedicated recipe includes alpha-mask checks even for solid draws.
#if MGFX_MESH_REFLECTION_FRAGMENT_CLIP
#undef MGFX_MESH_ALPHA_MASK
#define MGFX_MESH_ALPHA_MASK 1
#endif
// Only variants without cutout discard may perform depth tests and writes
// before fragment execution. Implicit depth injection has its own shader.
#if !MGFX_MESH_ALPHA_MASK
layout(early_fragment_tests) in;
#endif

#include "lib/scene_coverage.glsl"
#include "mgfx/TemporalMotionContract.h"
#ifndef MGFX_TEMPORAL_DEPTH_MODE
#define MGFX_TEMPORAL_DEPTH_MODE 0
#endif
#if MGFX_TEMPORAL_DEPTH_MODE < 0 || MGFX_TEMPORAL_DEPTH_MODE > 2
#error "Unsupported temporal depth observation mode"
#endif
layout(constant_id = 0) const bool kTranslucentSurface = false;
// Only a separately admitted extended-material pipeline enables terrain.
layout(constant_id = 2) const bool kTerrainLayeredRecipe = false;
// DirectForward single-cascade pipelines specialize this true so SPIR-V DCE
// eliminates shadowMaps[1..2] and lightSpaceMatrices[1..2].
layout(constant_id = 3) const bool kDirectSingleShadowCascade = false;

#ifndef MGFX_MESH_WRITE_NORMAL_GBUFFER
#define MGFX_MESH_WRITE_NORMAL_GBUFFER 1
#endif
#ifndef MGFX_MESH_WRITE_VELOCITY
#define MGFX_MESH_WRITE_VELOCITY MGFX_MESH_WRITE_NORMAL_GBUFFER
#endif

#ifndef MGFX_MESH_DIRECT_OUTPUT
#define MGFX_MESH_DIRECT_OUTPUT 0
#endif
#if MGFX_MESH_DIRECT_OUTPUT && MGFX_MESH_WRITE_NORMAL_GBUFFER
#error "MGFX_MESH_DIRECT_OUTPUT requires MGFX_MESH_WRITE_NORMAL_GBUFFER=0"
#endif
#if MGFX_MESH_DIRECT_OUTPUT && MGFX_MESH_WRITE_VELOCITY
#error "MGFX_MESH_DIRECT_OUTPUT does not write velocity"
#endif

#ifndef MGFX_MESH_STABLE_BASE
#define MGFX_MESH_STABLE_BASE 0
#endif

#ifndef MGFX_MESH_CORE_MATERIAL
#define MGFX_MESH_CORE_MATERIAL 0
#endif

#ifndef MGFX_MESH_ARRAY_MATERIAL
#define MGFX_MESH_ARRAY_MATERIAL 0
#endif
#if MGFX_MESH_ARRAY_MATERIAL && (!MGFX_MESH_CORE_MATERIAL || !MGFX_MESH_DIRECT_OUTPUT || MGFX_MESH_ALPHA_MASK)
#error "MGFX_MESH_ARRAY_MATERIAL requires opaque CorePbr DirectOutput recipe"
#endif

#ifndef MGFX_MESH_LIGHTING_STAGE
#define MGFX_MESH_LIGHTING_STAGE 0
#endif

#ifndef MGFX_MESH_AMBIENT_STAGE
#define MGFX_MESH_AMBIENT_STAGE 0
#endif

#ifndef MGFX_MESH_AMBIENT_PROBE
#define MGFX_MESH_AMBIENT_PROBE 0
#endif

layout(location = 0) in vec3  vWorldPos;
layout(location = 1) in vec3  vWorldNormal;
layout(location = 2) in vec2  vUV;
layout(location = 3) in vec4  vColor;
layout(location = 4) in vec4  vTangent;
#if !MGFX_MESH_STABLE_BASE
layout(location = 5) in float vViewSpaceDist;
#else
const float vViewSpaceDist = 0.0;
#endif
layout(location = 6) in vec4  vPbrOverride;
#if MGFX_MESH_LIGHTING_STAGE >= 3 || MGFX_MESH_LIGHTING_STAGE == 0
layout(location = 10) in vec3 vReceiverSunTransmittance;
#endif
#if !MGFX_MESH_STABLE_BASE || MGFX_MESH_WRITE_VELOCITY
layout(location = 7) in vec4  vClipPos;
#else
const vec4 vClipPos = vec4(0.0);
#endif
#if MGFX_MESH_WRITE_VELOCITY
layout(location = 8) in vec4  vPrevClipPos;
#endif
#if !MGFX_MESH_STABLE_BASE
layout(location = 9) in float vReliefCurvature;
#else
const float vReliefCurvature = 0.0;
#endif

layout(set = 0, binding = 0, std140) uniform AtmosphereBlock {
    vec4 horizonTint;
    vec4 zenithTint;
    vec4 atmosControl;
    vec4 groundTint;
} atmos;

#include "lib/atmosphere.glsl"
#include "lib/brdf.glsl"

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
    return clamp(max(dot(dx, dx), dot(dy, dy)), 0.0, 1.0);
}

float roughnessWithNormalAA(float perceptualRoughness, float normalVariance) {
    float r = clamp(perceptualRoughness, 0.04, 1.0);
    float alpha = r * r;
    float aaAlpha = clamp(alpha + clamp(normalVariance, 0.0, 1.0) * 0.20, alpha, 1.0);
    return clamp(sqrt(aaAlpha), r, 1.0);
}

float specularOcclusion(float NoV, float ao, float perceptualRoughness) {
    if (ao >= 0.999) return 1.0;
#if MGFX_MESH_DIRECT_OUTPUT
    mediump float visibility = clamp((NoV + ao) * 4.0, 0.0, 1.02);
    return clamp(ao * visibility, 0.0, 1.0);
#else
    return clamp(pow(max(NoV + ao, 0.0), exp2(-16.0 * perceptualRoughness - 1.0))
                 - 1.0 + ao, 0.0, 1.0);
#endif
}

vec3 orthogonalTangent(vec3 n) {
    vec3 axis = (abs(n.z) < 0.999) ? vec3(0.0, 0.0, 1.0)
                                  : vec3(0.0, 1.0, 0.0);
    return safeNormalizeOr(cross(axis, n), vec3(1.0, 0.0, 0.0));
}

// Preserve safeNormalizeOr's finite and length checks while avoiding the
// orthogonal fallback calculation for the usual valid tangent frame.
vec3 safeNormalizeOrOrthogonal(vec3 v, vec3 fallbackNormal) {
    if (any(isnan(v)) || any(isinf(v))) return orthogonalTangent(fallbackNormal);
    float len2 = dot(v, v);
    if (len2 > EPS * EPS) return v * inversesqrt(len2);
    return orthogonalTangent(fallbackNormal);
}

#define MAX_LIGHTS 16
struct GPULight {
    vec4 positionKind;
    vec4 colorRadiance;
    vec4 spotParams;
    vec4 auxiliary;
    vec4 areaRight;
    vec4 areaUp;
};
layout(std430, set = 0, binding = 1) readonly buffer LightsBlock {
    uint     activeCount;
    uint     _pad0;
    uint     _pad1;
    uint     _pad2;
    GPULight lights[];
} lightsData;

struct Cluster {
    uint offset;
    uint count;
};

layout(std430, set = 0, binding = 9) readonly buffer ClusterGrid {
    Cluster clusters[];
} clusterGrid;

layout(std430, set = 0, binding = 10) readonly buffer ClusterIndices {
    uint globalIndexCount;
    float depthScale;
    float depthBias;
    uint indices[];
} clusterIndices;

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

mat4 activeViewProjection() {
    return (gl_ViewIndex != 0) ? view.rightViewProjection : view.viewProjection;
}
mat4 activeInvViewProjection() {
    return (gl_ViewIndex != 0) ? view.rightInvViewProjection : view.invViewProjection;
}
vec3 activeEyePosWorld() {
    return (gl_ViewIndex != 0) ? view.rightEyePosWorld.xyz : view.eyePosWorld.xyz;
}

#if MGFX_MESH_ARRAY_MATERIAL
struct MaterialScalarsSlice {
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
    MaterialScalarsSlice slices[32];
} matArray_;
uint resolveDomainMaterialSlice() {
    float raw = vPbrOverride.z;
    if (isnan(raw) || isinf(raw) || raw <= 0.0) return 0u;
    return min(uint(raw + 0.5), 31u);
}
MaterialScalarsSlice mat_;
#else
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
#endif

#include "mgfx/MaterialFlagsContract.h"
#include "lib/material_flags.glsl"
const uint MAT_TEX_NORMAL = MGFX_MATERIAL_FLAG_NORMAL;
const uint MAT_TEX_CLEARCOAT_NORMAL = MGFX_MATERIAL_FLAG_CLEARCOAT_NORMAL;
const uint MAT_TEX_NORMAL_MEAN = MGFX_MATERIAL_FLAG_NORMAL_MEAN;
const uint MAT_TEX_CLEARCOAT_NORMAL_MEAN = MGFX_MATERIAL_FLAG_CLEARCOAT_NORMAL_MEAN;
const uint MAT_TEX_MRAO_ALPHA_WETNESS = MGFX_MATERIAL_FLAG_MRAO_ALPHA_WETNESS;
const uint MAT_FLAG_SCENE_DEPTH_WATER = MGFX_MATERIAL_FLAG_SCENE_DEPTH_WATER;
const uint MAT_TEX_ALBEDO = MGFX_MATERIAL_FLAG_ALBEDO;
const uint MAT_TEX_METALLIC_ROUGHNESS = MGFX_MATERIAL_FLAG_METALLIC_ROUGHNESS;
const uint MAT_TEX_OCCLUSION = MGFX_MATERIAL_FLAG_OCCLUSION;
const uint MAT_TEX_EMISSIVE = MGFX_MATERIAL_FLAG_EMISSIVE;
const uint MAT_TEX_TRANSMISSION = MGFX_MATERIAL_FLAG_TRANSMISSION;
const uint MAT_TEX_SPECULAR = MGFX_MATERIAL_FLAG_SPECULAR;
const uint MAT_TEX_SPECULAR_COLOR = MGFX_MATERIAL_FLAG_SPECULAR_COLOR;
const uint MAT_TEX_THICKNESS = MGFX_MATERIAL_FLAG_THICKNESS;
const uint MAT_TEX_IRIDESCENCE = MGFX_MATERIAL_FLAG_IRIDESCENCE;
const uint MAT_TEX_IRIDESCENCE_THICKNESS = MGFX_MATERIAL_FLAG_IRIDESCENCE_THICKNESS;
const uint MAT_TEX_SHEEN_COLOR = MGFX_MATERIAL_FLAG_SHEEN_COLOR;
const uint MAT_TEX_SHEEN_ROUGHNESS = MGFX_MATERIAL_FLAG_SHEEN_ROUGHNESS;
const uint MAT_TEX_CLEARCOAT = MGFX_MATERIAL_FLAG_CLEARCOAT;
const uint MAT_TEX_CLEARCOAT_ROUGHNESS = MGFX_MATERIAL_FLAG_CLEARCOAT_ROUGHNESS;
const uint MAT_TEX_ANISOTROPY = MGFX_MATERIAL_FLAG_ANISOTROPY;
const uint MAT_TEX_HEIGHT = MGFX_MATERIAL_FLAG_HEIGHT;
const uint MAT_TEX_WORLD_WETNESS = MGFX_MATERIAL_FLAG_WORLD_WETNESS;
const uint MAT_TEX_OCCLUSION_SHARES_MRAO = MGFX_MATERIAL_FLAG_OCCLUSION_SHARES_MRAO;

const uint MAT_EXT_WATER_SOLID_TOP        = MGFX_MATERIAL_EXT_WATER_SOLID_TOP;
const uint MAT_EXT_MRAO_ALPHA_EMISSIVE    = MGFX_MATERIAL_EXT_MRAO_ALPHA_EMISSIVE_MASK;
const uint MAT_EXT_TOKSVIG_ROUGHNESS_BAKED = MGFX_MATERIAL_EXT_TOKSVIG_ROUGHNESS_BAKED;

uint decodeMaterialExtFlags(float encoded) {
    return (encoded > 0.0) ? uint(encoded + 0.5) : 0u;
}

bool hasMaterialTexture(uint flags, uint bit) {
    return (flags & bit) != 0u;
}

#if MGFX_MESH_ARRAY_MATERIAL
layout(set = 1, binding = 1)  uniform sampler2DArray albedoArraySampler;
layout(set = 1, binding = 2)  uniform sampler2DArray normalArraySampler;
layout(set = 1, binding = 3)  uniform sampler2DArray metallicRoughnessArraySampler;
#else
layout(set = 1, binding = 1)  uniform sampler2D albedoSampler;
layout(set = 1, binding = 2)  uniform sampler2D normalSampler;
layout(set = 1, binding = 3)  uniform sampler2D metallicRoughnessSampler;
#endif
layout(set = 1, binding = 4)  uniform sampler2D emissiveSampler;
layout(set = 1, binding = 5)  uniform sampler2D occlusionSampler;
layout(set = 1, binding = 6)  uniform sampler2D transmissionSampler;
layout(set = 1, binding = 7)  uniform sampler2D specularSampler;
layout(set = 1, binding = 8)  uniform sampler2D specularColorSampler;
layout(set = 1, binding = 9)  uniform sampler2D thicknessSampler;
layout(set = 1, binding = 10) uniform sampler2D iridescenceSampler;
layout(set = 1, binding = 11) uniform sampler2D iridescenceThicknessSampler;
layout(set = 1, binding = 12) uniform sampler2D sheenColorSampler;
layout(set = 1, binding = 13) uniform sampler2D sheenRoughnessSampler;
layout(set = 1, binding = 14) uniform sampler2D clearcoatSampler;
layout(set = 1, binding = 15) uniform sampler2D clearcoatRoughnessSampler;
layout(set = 1, binding = 16) uniform sampler2D clearcoatNormalSampler;
layout(set = 1, binding = 17) uniform sampler2D anisotropySampler;
layout(set = 1, binding = 18) uniform sampler2D heightSampler;

layout(set = 0, binding = 3)  uniform sampler2DShadow shadowMaps[3];
layout(set = 0, binding = 7)  uniform sampler2DShadow shadowAtlas;
layout(set = 0, binding = 4)  uniform sampler2D opaqueSceneMap;
layout(set = 0, binding = 5)  uniform samplerCube envIrradianceMap;
layout(set = 0, binding = 6)  uniform samplerCube envRadianceMap;
layout(set = 0, binding = 14) uniform sampler2D opaqueDepthMap;
layout(set = 0, binding = 15) uniform sampler2D planarReflectionMap;

#include "lib/water_optics.glsl"
#include "lib/water_receiver_buffers.glsl"
#include "lib/water_receiver_coverage.glsl"
#include "lib/water_foam_detail.glsl"
#include "lib/ocean_micro_normal.glsl"
#include "lib/planar_reflection.glsl"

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
#if MGFX_TEMPORAL_DEPTH_MODE == 1
layout(location = 1 + MGFX_MESH_WRITE_NORMAL_GBUFFER) out vec4 outVelocity;
#else
layout(location = 1 + MGFX_MESH_WRITE_NORMAL_GBUFFER) out vec2 outVelocity;
#endif
#if MGFX_TEMPORAL_DEPTH_MODE == 2
layout(location = 2 + MGFX_MESH_WRITE_NORMAL_GBUFFER) out float outExpectedPreviousDepth;
#endif
#endif

void writeNormalGBuffer(vec3 n, float roughnessOrMask) {
#if MGFX_MESH_WRITE_NORMAL_GBUFFER
    outNormal = vec4(n, roughnessOrMask);
#endif
#if MGFX_MESH_WRITE_VELOCITY
#if MGFX_TEMPORAL_DEPTH_MODE == 0
    // Both clips come from the vertex's actual current/accepted previous
    // transforms. Keep projection jitter: TAA addresses the previous raster grid.
    vec2 currentNdc = vClipPos.xy / max(vClipPos.w, EPS);
    vec2 prevNdc = vPrevClipPos.xy / max(vPrevClipPos.w, EPS);
    outVelocity = (currentNdc - prevNdc) * 0.5;
#else
    // The CPU proves the accepted model and deformation signature. For the
    // bounded wind route, mesh.vert also evaluates that eye's accepted wind,
    // gust strength and phase. Tagged instance indices select CPU-proven
    // accepted world matrices in mesh.vert.
    bool valid = (pc.featureFlags & 2048u) != 0u &&
                 !any(isnan(vClipPos)) && !any(isinf(vClipPos)) &&
                 !any(isnan(vPrevClipPos)) && !any(isinf(vPrevClipPos)) &&
                 vClipPos.w > EPS && vPrevClipPos.w > EPS;
    vec2 motion = vec2(0.0);
    float previousDepth = MGFX_TEMPORAL_INVALID_EXPECTED_DEPTH;
    if (valid) {
        vec3 previousNdc = vPrevClipPos.xyz / vPrevClipPos.w;
        motion = (vClipPos.xy / vClipPos.w - previousNdc.xy) * 0.5;
        valid = !any(isnan(motion)) && !any(isinf(motion)) &&
                !isnan(previousNdc.z) && !isinf(previousNdc.z) &&
                previousNdc.z >= 0.0 && previousNdc.z < 1.0;
        if (valid) previousDepth = previousNdc.z;
        else motion = vec2(0.0);
    }
#if MGFX_TEMPORAL_DEPTH_MODE == 1
    outVelocity = valid ? vec4(motion, previousDepth, 1.0) : vec4(0.0);
#else
    outVelocity = motion;
    outExpectedPreviousDepth = previousDepth;
#endif
#endif
#endif
}

vec3 sampleAnalyticalSky(vec3 dirWorld) {
    return sampleAnalyticalSky(dirWorld,
                               atmos.horizonTint.rgb,
                               atmos.zenithTint.rgb,
                               atmos.groundTint.rgb,
                               atmos.horizonTint.a);
}

vec3 sceneBackgroundRadianceForRay(vec3 rayDir, vec3 origin) {
    return sampleAnalyticalSky(rayDir);
}

vec3 planarReflectionRadiance(vec3 fallback, vec3 normal, float roughness) {
    if ((pc.featureFlags & 1048576u) == 0u || planar.z <= 0.0 || planar.w <= 0.0) return fallback;
    vec2 imageUV;
    vec3 reflectedRay;
    if (!planarReflectionCoordinates(activeViewProjection(), activeEyePosWorld(), vWorldPos,
            normal, planar.x, planar.zw, textureSize(planarReflectionMap, 0), true, imageUV, reflectedRay))
        return fallback;
    vec3 sky = sceneBackgroundRadianceForRay(reflectedRay, vWorldPos);
    return planarFilteredRadiance(planarReflectionMap, imageUV, planar.zw, roughness, sky);
}

#if MGFX_MESH_DIRECT_OUTPUT
#include "lib/tonemap.glsl"
#include "lib/present_direct.glsl"
vec4 presentOut(vec3 hdr, float alpha) {
    return vec4(presentDirect(hdr, view.presentParams, gl_FragCoord.xy), alpha);
}
#else
vec4 presentOut(vec3 hdr, float alpha) { return vec4(hdr, alpha); }
#endif

#include "lib/mesh_color_observation.glsl"
#include "lib/mesh_terrain_layers.glsl"
#include "lib/mesh_water_detail.glsl"
#include "lib/mesh_material_eval.glsl"
#include "lib/mesh_stage3_clustered.glsl"
#include "lib/mesh_stage1_studio.glsl"
#include "lib/mesh_refraction_volume.glsl"

void main() {
#if MGFX_MESH_ARRAY_MATERIAL
    mat_ = matArray_.slices[resolveDomainMaterialSlice()];
#endif
#if MGFX_MESH_REFLECTION_FRAGMENT_CLIP
    // Mirroring reverses facing; the fallback pipeline disables fixed culling
    // and the per-draw bit restores the original single-sided material rule.
    if (planar.y > 0.5 &&
        (any(isnan(vWorldPos)) || any(isinf(vWorldPos)) || vWorldPos.y < planar.x ||
         (((pc.featureFlags & 2097152u) != 0u) && gl_FrontFacing))) discard;
#endif
    uint materialTextureFlags = decodeMaterialFlags(mat_.transmissionVolume.w);
    uint materialExtFlags = decodeMaterialExtFlags(mat_.waterOptics.w);
    MeshWaterDetail waterDetail = evaluateMeshWaterDetail(materialTextureFlags);
    if (evaluateMeshUnlitFastPath(materialTextureFlags, waterDetail)) {
        return;
    }

    MeshSurfaceState s;
    evaluateMeshGeometryAndNormals(materialTextureFlags, waterDetail, s);
    applyMeshWaterMicroNormal(waterDetail, s.N);

#if MGFX_MESH_DIRECT_OUTPUT
    vec3 viewDelta = activeEyePosWorld() - vWorldPos;
    float viewLen2 = dot(viewDelta, viewDelta);
    mediump vec3 V = (viewLen2 > EPS * EPS) ? (viewDelta * inversesqrt(viewLen2)) : s.Ng;
    mediump vec3 N = s.N;
#else
    vec3 V = safeNormalizeOr(activeEyePosWorld() - vWorldPos, s.Ng);
    vec3 N = s.N;
#endif
#if !MGFX_MESH_CORE_MATERIAL
    vec3 Ncc = s.Ncc;
#endif

#if MGFX_MESH_DIRECT_OUTPUT
    // DirectForward Stage-1 clamps direct studio roughness >= 0.24 and uses
    // baked Toksvig / normal-mean mip variance (`s.normalTextureVariance`),
    // avoiding screen-space `dFdx(N)`/`dFdy(N)` quad-helper stalls on mobile.
    float normalAaVariance = s.normalTextureVariance + waterDetail.oceanUnresolvedVariance;
    float clearcoatNormalAaVariance = 0.0;
#else
    float normalAaVariance = normalDerivativeVariance(N);
    normalAaVariance = max(normalAaVariance, s.normalTextureVariance)
                     + waterDetail.oceanUnresolvedVariance;
#if !MGFX_MESH_CORE_MATERIAL
    float clearcoatNormalAaVariance = normalDerivativeVariance(Ncc);
    clearcoatNormalAaVariance = s.hasClearcoatLobe
        ? max(clearcoatNormalAaVariance, s.clearcoatTextureVariance)
        : 0.0;
#else
    float clearcoatNormalAaVariance = 0.0;
#endif
#endif

    evaluateMeshMraoAndWeather(materialTextureFlags, waterDetail, s, normalAaVariance, clearcoatNormalAaVariance);
    N = s.N;
#if !MGFX_MESH_CORE_MATERIAL
    Ncc = s.Ncc;
#endif

#if MGFX_MESH_DIRECT_OUTPUT
    mediump float roughness = s.roughness;
#else
    float roughness = s.roughness;
#endif
    roughness = roughnessWithNormalAA(roughness, normalAaVariance);
    s.roughness = roughness;

#if MGFX_MESH_LIGHTING_STAGE == 0
    float baseNdotL = max(dot(N, normalize(vec3(0.4, 1.0, 0.5))), 0.0);
    outColor = presentOut(sanitizeHdr(s.baseAlbedo * (vec3(0.06) + baseNdotL)), s.baseAlpha);
    writeNormalGBuffer(N, roughness);
    return;
#endif

    evaluateMeshEmissiveAndExtensions(materialTextureFlags, materialExtFlags, waterDetail, s);
#if !MGFX_MESH_CORE_MATERIAL
    float ccRoughness = s.ccRoughness;
    ccRoughness = roughnessWithNormalAA(ccRoughness, clearcoatNormalAaVariance);
    s.ccRoughness = ccRoughness;
#endif

#if MGFX_MESH_DIRECT_OUTPUT
    mediump vec3 F0 = computeF0(s.baseAlbedo, s.metallic, s.ior, s.specColor, s.specWeight);
#else
    vec3 F0 = computeF0(s.baseAlbedo, s.metallic, s.ior, s.specColor, s.specWeight);
#endif

#if MGFX_MESH_LIGHTING_STAGE == 1
    vec3 stage1Final = evaluateStage1StudioPbr(s, V, F0);
    outColor = presentOut(stage1Final, s.baseAlpha);
    writeNormalGBuffer(N, roughness);
    return;
#endif

    // Implicit G-buffer injection uses its dedicated depth-replacing shader.
    if (pc.renderMode == 1u) {
        float NdotL = max(dot(N, normalize(vec3(0.4, 1.0, 0.5))), 0.0);
        vec3 lit = s.baseAlbedo * (vec3(0.06) + NdotL);
        outColor = presentOut(sanitizeHdr(lit), s.baseAlpha);
        writeNormalGBuffer(N, 1.0);
        return;
    }

    vec3 ambientIrradiance;
    vec3 ambient = evaluateStage2And3Ambient(s, V, F0, ambientIrradiance);

#if MGFX_MESH_LIGHTING_STAGE == 2
    outColor = presentOut(min(sanitizeHdr(ambient), vec3(64.0)), s.baseAlpha);
    writeNormalGBuffer(N, roughness);
    return;
#endif

#if !MGFX_MESH_CORE_MATERIAL
    float preparedTransmission = -1.0;
#endif
#if MGFX_MESH_LIGHTING_STAGE >= 3 || MGFX_MESH_LIGHTING_STAGE == 0
    MeshSurfaceState directSurface = s;
#if !MGFX_MESH_CORE_MATERIAL
    // Reuse this masked transmission for the surface branch below. F0 was
    // computed from the original albedo, so only the diffuse lobe changes.
    bool solidSurface = ((materialExtFlags & MAT_EXT_WATER_SOLID_TOP) != 0u) &&
        surfaceWaterOpticsEnabled(pc.featureFlags, mat_.normalAlphaIor.z, mat_.transmissionVolume.x);
    bool lagoonSceneWater = !surfaceWaterOpticsEnabled(pc.featureFlags, mat_.normalAlphaIor.z, mat_.transmissionVolume.x) &&
        (pc.featureFlags & 524288u) != 0u && (pc.featureFlags & 128u) != 0u &&
        (materialTextureFlags & MAT_FLAG_SCENE_DEPTH_WATER) != 0u &&
        mat_.normalAlphaIor.z > 1.001 && mat_.transmissionVolume.x > 0.0;
    if (!meshTerrainEnabled() && (solidSurface || lagoonSceneWater)) {
        preparedTransmission = clamp(mat_.transmissionVolume.x, 0.0, 1.0);
        if (hasMaterialTexture(materialTextureFlags, MAT_TEX_TRANSMISSION)) {
            preparedTransmission *= texture(transmissionSampler, s.uv).r;
            preparedTransmission = clamp(preparedTransmission, 0.0, 1.0);
        }
        float coverage = solidSurface
            ? solidTopWaterCoverage(preparedTransmission, waterDetail.observedFoam, s.baseAlpha, 1.0).x
            : lagoonWaterCoverage(preparedTransmission, vColor.a, waterDetail.observedFoam);
        directSurface.baseAlbedo *= 1.0 - coverage;
    }
#endif
    vec3 direct = evaluateStage3ClusteredDirect(directSurface, V, F0);
#else
    vec3 direct = vec3(0.0);
#endif

    const float instanceEmission = clamp(waterDetail.surfaceOverride.w, 0.0, 16.0);
    vec3 emissive = s.emissiveColor * s.emissiveStr + waterDetail.vertexTint * instanceEmission;
    vec3 finalColor = min(sanitizeHdr(ambient), vec3(64.0))
                    + min(sanitizeHdr(direct), vec3(64.0))
                    + min(sanitizeHdr(emissive), vec3(64.0));

    float baseAlpha = s.baseAlpha;
#if !MGFX_MESH_CORE_MATERIAL
    if (!meshTerrainEnabled()) {
        applyMeshRefractionAndVolume(materialTextureFlags, s, waterDetail, V, ambientIrradiance, direct, emissive,
                                     preparedTransmission, finalColor, baseAlpha);
    }
#endif

    const bool invalidFinal = any(isnan(finalColor)) || any(isinf(finalColor));
    outColor = presentOut(sanitizeHdr(invalidFinal ? s.baseAlbedo : finalColor), baseAlpha);
    writeNormalGBuffer(N, roughness);
}
