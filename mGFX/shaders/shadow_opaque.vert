// shaders/shadow_opaque.vert - position-only vertex shader for opaque shadow casters.
//!variant MGFX_MESH_AFFINE64=1
//!variant MGFX_MESH_RIGID32=1
//!variant MGFX_MESH_RIGID32=1 MGFX_MESH_AFFINE64=1
//
// Fully opaque casters cannot alpha-discard, so the fast path needs only
// position plus instance/group transforms. Masked cutout casters use
// shadow.vert, which additionally forwards UV and tint alpha to shadow.frag.

#version 460

#include "lib/vertex_transform.glsl"

#ifndef MGFX_MESH_RIGID32
#define MGFX_MESH_RIGID32 0
#endif
#ifndef MGFX_MESH_AFFINE64
#define MGFX_MESH_AFFINE64 0
#endif

layout(location = 0) in vec3 inPosition;

#if MGFX_MESH_AFFINE64
layout(location = 5) in vec4 inInstRow0;
layout(location = 6) in vec4 inInstRow1;
layout(location = 7) in vec4 inInstRow2;
layout(location = 10) in vec4 inInstPbrOverride;
#else
layout(location = 5) in vec4 inInstModel0;
layout(location = 6) in vec4 inInstModel1;
layout(location = 7) in vec4 inInstModel2;
layout(location = 8) in vec4 inInstModel3;
layout(location = 10) in vec4 inInstPbrOverride;
#endif
#if !MGFX_MESH_RIGID32
layout(location = 11) in uvec4 inJoints;
layout(location = 12) in vec4 inWeights;

layout(set = 0, binding = 8, std430) readonly buffer JointBuffer {
    mat4 jointMatrices[];
};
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
    vec4 presentParams;
    vec4 gustParams;
} view;

layout(push_constant, std430) uniform Push {
    mat4 modelMatrix;
    vec4 baseColor;
    uint renderMode;
    uint shadowCascadeIdx;
    uint shadowMatrixSpace;
    uint featureFlags;
} pc;

void main() {
#if MGFX_MESH_AFFINE64
    mat4 instModel = transpose(mat4(inInstRow0, inInstRow1, inInstRow2, vec4(0.0, 0.0, 0.0, 1.0)));
#else
    mat4 instModel = mat4(inInstModel0, inInstModel1, inInstModel2, inInstModel3);
#endif
    mat4 model     = ((pc.featureFlags & 8u) != 0u) ? instModel : (pc.modelMatrix * instModel);

    vec4 localPos = vec4(inPosition, 1.0);

    // Mirrors mesh.vert's skin block (see there for the full rationale) so
    // an animated caster's shadow tracks its actual pose instead of casting
    // a frozen bind-pose silhouette.
#if !MGFX_MESH_RIGID32
    if ((pc.featureFlags & 512u) != 0u && mgfxHasValidSkinWeights(inWeights)) {
        uint jointOffset = floatBitsToUint(inInstPbrOverride.z);
        mat4 skinMat =
            inWeights.x * jointMatrices[jointOffset + inJoints.x] +
            inWeights.y * jointMatrices[jointOffset + inJoints.y] +
            inWeights.z * jointMatrices[jointOffset + inJoints.z] +
            inWeights.w * jointMatrices[jointOffset + inJoints.w];
        localPos = skinMat * localPos;
    }
#endif

    vec4 worldPos  = model * localPos;

    // Procedural Wind Foliage Sway (Phase 4.4+)
    if ((pc.featureFlags & 256u) != 0u) {
        vec4 windParams = view.windParams;
#if MGFX_MESH_AFFINE64
        if (inInstPbrOverride.w <= -64.0) {
            windParams.xyz *= min(1.0, max(-inInstPbrOverride.w - 64.0, 0.0) / max(length(windParams.xyz), 1e-6));
        }
#else
        if (inInstPbrOverride.w <= -10000.0) {
            windParams.xyz *= min(1.0, max(-inInstPbrOverride.w - 10000.0, 0.0) / max(length(windParams.xyz), 1e-6));
        }
#endif
        worldPos.xyz = applyFoliageWindOffset(worldPos.xyz, inPosition.y, windParams,
                                              (pc.featureFlags & 8192u) != 0u, view.gustParams.x);
    }

    if (pc.shadowMatrixSpace == 1u) {
        uint idx = min(pc.shadowCascadeIdx, 3u);
        gl_Position = view.shadowLightMatrices[idx] * worldPos;
    } else {
        uint idx = min(pc.shadowCascadeIdx, 2u);
        gl_Position = view.lightSpaceMatrices[idx] * worldPos;
    }
}
