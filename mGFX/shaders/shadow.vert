// shaders/shadow.vert — depth-only vertex shader for the shadow map pass.
//!variant MGFX_MESH_AFFINE64=1
//!variant MGFX_MESH_RIGID32=1
//!variant MGFX_MESH_RIGID32=1 MGFX_MESH_AFFINE64=1
//
// Phase 3.1 + 3.2: cascaded shadow mapping AND multi-light shadow atlas.
// The engine renders the shadow pipeline once per "shadow source":
//   - cascades (kNumShadowCascades=3 invocations, space=0):
//       reads `view.lightSpaceMatrices[pc.shadowCascadeIdx]`
//       writes into the corresponding cascade depth image
//   - atlas tiles (up to kMaxShadowedLights=4 invocations, space=1):
//       reads `view.shadowLightMatrices[pc.shadowCascadeIdx]`
//       writes into the corresponding 1024² quadrant of the shadow atlas
//
// Same vertex/instance bindings as mesh.vert (binding 0 = per-vertex
// position+..., binding 1 = per-instance model+...), but only the attributes
// needed for depth and alpha-mask clipping are consumed. The GPU still strides
// past the unused attributes; declaring only consumed inputs silences the
// "attribute at location N not consumed" pipeline-creation warning.

#version 460

#include "lib/vertex_transform.glsl"

#ifndef MGFX_MESH_RIGID32
#define MGFX_MESH_RIGID32 0
#endif
#ifndef MGFX_MESH_AFFINE64
#define MGFX_MESH_AFFINE64 0
#endif

// Per-vertex (binding 0).
layout(location = 0) in vec3 inPosition;
layout(location = 2) in vec2 inUV;
#if MGFX_MESH_RIGID32
layout(location = 3) in vec4 inRigidColorUnorm;
#define inColor vec4(inRigidColorUnorm.rgb * 1.5, inRigidColorUnorm.a)
#else
layout(location = 3) in vec4 inColor;
#endif

// Per-instance (binding 1).
#if MGFX_MESH_AFFINE64
layout(location = 5) in vec4 inInstRow0;
layout(location = 6) in vec4 inInstRow1;
layout(location = 7) in vec4 inInstRow2;
layout(location = 9) in vec4 inInstTintUnorm;
layout(location = 10) in vec4 inInstPbrOverride;
#define inInstBaseColorTint vec4(inInstTintUnorm.rgb * 1.5, inInstTintUnorm.a)
#else
layout(location = 5) in vec4 inInstModel0;
layout(location = 6) in vec4 inInstModel1;
layout(location = 7) in vec4 inInstModel2;
layout(location = 8) in vec4 inInstModel3;
layout(location = 9) in vec4 inInstBaseColorTint;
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
    uint shadowCascadeIdx;        // shadow pipeline only — matrix index
    uint shadowMatrixSpace;       // shadow pipeline only — 0=cascade, 1=atlas
    uint featureFlags;
} pc;

layout(location = 0) out vec2 vUV;
layout(location = 1) out vec4 vColor;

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

    vUV            = inUV;
    vColor         = inColor * pc.baseColor * inInstBaseColorTint;

    // Clamp on the GPU side too — a malformed push (idx out of bounds for
    // the selected space) would otherwise read garbage on hardware that
    // doesn't enforce robust buffer access for UBO arrays.
    if (pc.shadowMatrixSpace == 1u) {
        uint idx = min(pc.shadowCascadeIdx, 3u);
        gl_Position = view.shadowLightMatrices[idx] * worldPos;
    } else {
        uint idx = min(pc.shadowCascadeIdx, 2u);
        gl_Position = view.lightSpaceMatrices[idx] * worldPos;
    }
}
