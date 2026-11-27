// Albedo-only direct unlit vertex entry. Canonical Vertex96/Instance112
// storage; position, UV, color, placement and emission only. Deformation and
// caller overrides remain on the general shader through DrawQueue admission.
#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_multiview : enable
#include "lib/mesh_visibility.glsl"
#if MGFX_MESH_COMPACT_INSTANCE
#include "lib/compact_instance_transform.glsl"
#include "lib/vertex_transform.glsl"
#endif
//!variant MGFX_MESH_RIGID32=1
//!variant MGFX_MESH_AFFINE64=1
//!variant MGFX_MESH_RIGID32=1 MGFX_MESH_AFFINE64=1
//!variant MGFX_MESH_COMPACT_INSTANCE=1
//!variant MGFX_MESH_AFFINE64=1 MGFX_MESH_DOMAIN_ARRAY=1
//!variant MGFX_MESH_RIGID32=1 MGFX_MESH_AFFINE64=1 MGFX_MESH_DOMAIN_ARRAY=1

#ifndef MGFX_MESH_RIGID32
#define MGFX_MESH_RIGID32 0
#endif
#ifndef MGFX_MESH_AFFINE64
#define MGFX_MESH_AFFINE64 0
#endif
#ifndef MGFX_MESH_COMPACT_INSTANCE
#define MGFX_MESH_COMPACT_INSTANCE 0
#endif
#ifndef MGFX_MESH_DOMAIN_ARRAY
#define MGFX_MESH_DOMAIN_ARRAY 0
#endif

layout(location = 0) in vec3 inPosition;
layout(location = 2) in vec2 inUV;
#if MGFX_MESH_RIGID32
layout(location = 3) in vec4 inRigidColorUnorm;
#define inColor vec4(inRigidColorUnorm.rgb * 1.5, inRigidColorUnorm.a)
#else
layout(location = 3) in vec4 inColor;
#endif
#if MGFX_MESH_AFFINE64
layout(location = 5)  in vec4 inInstRow0;
layout(location = 6)  in vec4 inInstRow1;
layout(location = 7)  in vec4 inInstRow2;
#if MGFX_MESH_DOMAIN_ARRAY
layout(location = 8)  in uint inInstMaterialAndFlags;
#endif
layout(location = 9)  in vec4 inInstTintUnorm;
layout(location = 10) in vec4 inInstPbrOverride;
#define inInstBaseColorTint vec4(inInstTintUnorm.rgb * 1.5, inInstTintUnorm.a)
#elif MGFX_MESH_COMPACT_INSTANCE
layout(location = 5) in vec4 inInstPosRadius;
layout(location = 6) in vec4 inInstBaseColorTint;
layout(location = 7) in vec4 inInstPbrOverride;
layout(location = 8) in vec4 inInstVelocity;
#else
layout(location = 5) in vec4 inInstModel0;
layout(location = 6) in vec4 inInstModel1;
layout(location = 7) in vec4 inInstModel2;
layout(location = 8) in vec4 inInstModel3;
layout(location = 9) in vec4 inInstBaseColorTint;
layout(location = 10) in vec4 inInstPbrOverride;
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
    vec4 previousWindParams;
    vec4 previousGustParams;
    vec4 stage1KeyDirValid;
    vec4 stage1KeyColor;
    vec4 stage1FillDir;
    vec4 stage1FillColor;
    mat4 rightViewProjection;
} view;

layout(push_constant, std430) uniform Push {
    mat4 modelMatrix;
    vec4 baseColor;
    uint renderMode;
    uint shadowCascadeIdx;
    uint shadowMatrixSpace;
    uint featureFlags;
    vec4 extraData;
} pc;

// Keep emission interpolation before fragment clamping, as in mesh.frag.
layout(location = 0) out vec4 vColorEmission;
layout(location = 1) out vec2 vUV;
#if MGFX_MESH_DOMAIN_ARRAY
layout(location = 2) flat out uint vDomainSlice;
#endif

void main() {
#if MGFX_MESH_COMPACT_INSTANCE
    mat4 instModel = mgfxCompactInstanceModel(
        inInstPosRadius, inInstPbrOverride, inInstVelocity,
        pc.featureFlags, pc.extraData);
#elif MGFX_MESH_AFFINE64
    mat4 instModel = transpose(mat4(inInstRow0, inInstRow1, inInstRow2, vec4(0.0, 0.0, 0.0, 1.0)));
#else
    mat4 instModel = mat4(inInstModel0, inInstModel1, inInstModel2, inInstModel3);
#endif
    mat4 model = ((pc.featureFlags & 8u) != 0u) ? instModel : (pc.modelMatrix * instModel);
    vec4 worldPos = model * vec4(inPosition, 1.0);
#if MGFX_MESH_COMPACT_INSTANCE
    if ((pc.featureFlags & 256u) != 0u) {
        worldPos.xyz = applyFoliageWindOffset(worldPos.xyz, inPosition.y, view.windParams,
                                              (pc.featureFlags & 8192u) != 0u, view.gustParams.x);
    }
    float instEmission = mgfxCompactKineticEnabled(pc.featureFlags) ? 0.0 : inInstPbrOverride.w;
#else
    float instEmission = inInstPbrOverride.w;
#endif
    vec4 color = inColor * pc.baseColor * inInstBaseColorTint;
    vColorEmission = vec4(color.rgb, instEmission);
    vUV = inUV;
#if MGFX_MESH_DOMAIN_ARRAY
#if MGFX_MESH_AFFINE64
    vDomainSlice = inInstMaterialAndFlags & 0xFFFFu;
#else
    vDomainSlice = 0u;
#endif
#endif
    mat4 activeVP = (gl_ViewIndex != 0) ? view.rightViewProjection : view.viewProjection;
    gl_Position = applyMeshVisibility(activeVP * worldPos, pc.featureFlags);
}
