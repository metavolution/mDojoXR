// shaders/mesh_compact.vert — compact-instance vertex shader.
//!variant MGFX_MESH_STABLE_BASE=1
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_VELOCITY=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_VELOCITY=0 MGFX_MESH_RECEIVER_LIGHTING=0
//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_VELOCITY=0 MGFX_MESH_REFLECTION_CLIP=1
//
// COMPACT ABI (matches mgfx::vk::CompactInstanceData):
//
// Per-vertex   binding 0, 96 B stride (mgfx::vk::Vertex):
//   loc 0  vec3 position
//   loc 1  vec3 normal
//   loc 2  vec2 uv
//   loc 3  vec4 color           (COLOR_0; default white)
//   loc 4  vec4 tangent         (xyz=tangent, w=handedness)
//
// Per-instance binding 1, 64 B stride (mgfx::vk::CompactInstanceData):
//   loc 5     vec4 position/radius
//   loc 6     vec4 baseColorTint
//   loc 7     vec4 pbrOverride
//   loc 8     vec4 velocity
//   loc 11    uvec4 joints         (JOINTS_0, per-vertex — binding 0)
//   loc 12    vec4  weights        (WEIGHTS_0, per-vertex — binding 0)
//
// Push constants (mgfx::pbr::MeshPushConstantBlock, 112 B):
//   mat4   modelMatrix          (group/parent transform; multiplied into instance.model)
//   vec4   baseColor            (per-draw tint; multiplied into instance.baseColorTint)
//   uint   renderMode           (mode enum)
//   uint   shadowCascadeIdx     (shared ABI slot; compact draws do not claim rigid history)
//   uint   shadowMatrixSpace
//   uint   featureFlags         (bit 7=refraction, bit 8=windSway, bit 9=skinning,
//                                bits 10/11=compact kinetic,
//                                bit 13=windGust travelling fronts, needs bit 8)
//
// Set 0 binding 2: ViewBlock UBO (mgfx::pbr::ViewBlock, 864 B):
//   mat4 viewProjection
//   mat4 lightSpaceMatrices[3]   (per-cascade — Phase 3.1 PSSM)
//   mat4 shadowLightMatrices[4]  (per atlas tile — Phase 3.2)
//   vec4 cascadeSplits           (xyz = far view-space distances)
//   vec4 eyePosWorld
//   vec4 shadowAtlasParams       (x = tileSizeNorm, yzw reserved)
//   mat4 invViewProjection       (Phase 3.6 SSR — depth → world-pos reconstruct)
//
// Outputs (varyings) the fragment shader expects:
//   loc 0 vec3  vWorldPos
//   loc 1 vec3  vWorldNormal
//   loc 2 vec2  vUV
//   loc 3 vec4  vColor             COLOR_0 × pc.baseColor × instance.baseColorTint
//   loc 4 vec4  vTangent
//   loc 5 float vViewSpaceDist     gl_Position.w — frag picks cascade from this
//   loc 6 vec4  vPbrOverride       per-instance metallic/roughness override

#version 460

#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_multiview : enable
#include "lib/mesh_visibility.glsl"
#include "lib/compact_instance_transform.glsl"
#include "lib/vertex_transform.glsl"
#include "lib/mesh_frame.glsl"

#define EPS 1e-4

#ifndef MGFX_MESH_STABLE_BASE
#define MGFX_MESH_STABLE_BASE 0
#endif
#ifndef MGFX_MESH_WRITE_VELOCITY
#define MGFX_MESH_WRITE_VELOCITY 1
#endif

// Per-vertex inputs (binding 0)
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inColor;
layout(location = 4) in vec4 inTangent;

// Per-instance inputs (binding 1)
layout(location = 5)  in vec4 inInstPosRadius;
layout(location = 6)  in vec4 inInstBaseColorTint;
layout(location = 7)  in vec4 inInstPbrOverride;
layout(location = 8)  in vec4 inInstVelocity;
layout(location = 11) in uvec4 inJoints;
layout(location = 12) in vec4  inWeights;

layout(set = 0, binding = 8, std430) readonly buffer JointBuffer {
    mat4 jointMatrices[];
};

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
#ifndef MGFX_MESH_RECEIVER_LIGHTING
#define MGFX_MESH_RECEIVER_LIGHTING 1
#endif
#if MGFX_MESH_RECEIVER_LIGHTING
#include "lib/water_receiver_lighting.glsl"
#endif

layout(push_constant, std430) uniform Push {
    mat4 modelMatrix;
    vec4 baseColor;
    uint renderMode;
    uint shadowCascadeIdx;        // shadow pipeline only — matrix index
    uint shadowMatrixSpace;       // shadow pipeline only — 0=cascade, 1=atlas
    uint featureFlags;
    vec4 extraData;
} pc;

layout(location = 0) out vec3  vWorldPos;
#if MGFX_MESH_RECEIVER_LIGHTING
layout(location = 10) out vec3 vReceiverSunTransmittance;
#endif
layout(location = 1) out vec3  vWorldNormal;
layout(location = 2) out vec2  vUV;
layout(location = 3) out vec4  vColor;
layout(location = 4) out vec4  vTangent;
#if !MGFX_MESH_STABLE_BASE
layout(location = 5) out float vViewSpaceDist;
#endif
layout(location = 6) out vec4  vPbrOverride;
#if !MGFX_MESH_STABLE_BASE || MGFX_MESH_WRITE_VELOCITY || MGFX_MESH_RECEIVER_LIGHTING
layout(location = 7) out vec4  vClipPos;
#endif
#if MGFX_MESH_WRITE_VELOCITY
layout(location = 8) out vec4  vPrevClipPos;
#endif
// mesh.frag always consumes this varying. The compact path has no relief
// displacement, so explicitly provide the flat-surface value rather than
// leaving the fragment input undefined at the shader-stage boundary.
#if !MGFX_MESH_STABLE_BASE
layout(location = 9) out float vReliefCurvature;
#endif

void main() {
    mat4 instModel = mgfxCompactInstanceModel(
        inInstPosRadius, inInstPbrOverride, inInstVelocity,
        pc.featureFlags, pc.extraData);
    mat4 model     = pc.modelMatrix * instModel;

    vec4 localPos = vec4(inPosition, 1.0);
    vec3 localNormal = inNormal;
    vec3 localTangent = inTangent.xyz;

    // Compute skinning (Phase 76)
    if ((pc.featureFlags & 512u) != 0u && mgfxHasValidSkinWeights(inWeights)) {
        uint jointOffset = floatBitsToUint(inInstPbrOverride.z);
        mat4 skinMat =
            inWeights.x * jointMatrices[jointOffset + inJoints.x] +
            inWeights.y * jointMatrices[jointOffset + inJoints.y] +
            inWeights.z * jointMatrices[jointOffset + inJoints.z] +
            inWeights.w * jointMatrices[jointOffset + inJoints.w];

        localPos     = skinMat * localPos;
        localNormal  = mat3(skinMat) * localNormal;
        localTangent = mat3(skinMat) * localTangent;
    }

    vec4 worldPos    = model * localPos;

    // Procedural Wind Foliage Sway (Phase 4.4+)
    if ((pc.featureFlags & 256u) != 0u) {
        worldPos.xyz = applyFoliageWindOffset(worldPos.xyz, inPosition.y, view.windParams,
                                              (pc.featureFlags & 8192u) != 0u, view.gustParams.x);
    }

    vWorldPos        = worldPos.xyz;
    vWorldNormal     = transformWorldNormalCofactor(mat3(model), localNormal, EPS);
    vTangent         = vec4(mat3(model) * localTangent, inTangent.w);
    vUV              = inUV;
    vColor           = inColor * pc.baseColor * inInstBaseColorTint;
    if ((pc.featureFlags & (1u<<31)) != 0u) {
        float age=pc.extraData.x;
        vColor=age<0.0 ? vec4(1.0,0.0,1.0,1.0) :
            vec4(mix(vec3(0.05,0.85,0.30),vec3(0.95,0.08,0.04),clamp(age,0.0,1.0)),1.0);
    }
    if (mgfxCompactKineticEnabled(pc.featureFlags)) {
        float surge = inInstVelocity.w;
        vPbrOverride = (surge > 0.0) ? vec4(0.1, 0.1, -1.0, -1.0) : vec4(-1.0, -1.0, 0.0, 0.0);
    } else {
        vPbrOverride = inInstPbrOverride;
    }
#if MGFX_MESH_RECEIVER_LIGHTING
    vReceiverSunTransmittance=pc.renderMode==0u
        ?receiverSunTransmittance(worldPos.xyz,view.sunDirParam.xyz):vec3(1.0);
#endif
#if MGFX_MESH_REFLECTION_CLIP
    float planeDistance = worldPos.y - planar.x;
    gl_ClipDistance[0] = (isnan(planeDistance) || isinf(planeDistance)) ? -1.0 : planeDistance;
#endif
    mat4 activeVP    = (gl_ViewIndex != 0) ? view.rightViewProjection : view.viewProjection;
    gl_Position      = applyMeshVisibility(activeVP * worldPos, pc.featureFlags);
#if !MGFX_MESH_STABLE_BASE
    vViewSpaceDist   = gl_Position.w;
#endif
#if !MGFX_MESH_STABLE_BASE || MGFX_MESH_WRITE_VELOCITY || MGFX_MESH_RECEIVER_LIGHTING
    vClipPos = gl_Position;
#endif
#if MGFX_MESH_WRITE_VELOCITY
    vPrevClipPos = applyMeshVisibility(view.prevViewProjection * worldPos, pc.featureFlags);
#endif
}
