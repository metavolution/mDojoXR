// Alpha-tested compact-instance shadow caster.
// Shares the exact CompactInstanceData transform with mesh_compact.vert.
#version 460

#include "lib/compact_instance_transform.glsl"
#include "lib/vertex_transform.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inColor;
layout(location = 5) in vec4 inInstPosRadius;
layout(location = 6) in vec4 inInstBaseColorTint;
layout(location = 7) in vec4 inInstPbrOverride;
layout(location = 8) in vec4 inInstVelocity;
layout(location = 11) in uvec4 inJoints;
layout(location = 12) in vec4 inWeights;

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

layout(location = 0) out vec2 vUV;
layout(location = 1) out vec4 vColor;

void main() {
    mat4 instModel = mgfxCompactInstanceModel(
        inInstPosRadius, inInstPbrOverride, inInstVelocity,
        pc.featureFlags, pc.extraData);
    mat4 model = ((pc.featureFlags & 8u) != 0u) ? instModel : (pc.modelMatrix * instModel);
    vec4 localPos = vec4(inPosition, 1.0);

    if ((pc.featureFlags & 512u) != 0u && mgfxHasValidSkinWeights(inWeights)) {
        uint jointOffset = floatBitsToUint(inInstPbrOverride.z);
        mat4 skinMat =
            inWeights.x * jointMatrices[jointOffset + inJoints.x] +
            inWeights.y * jointMatrices[jointOffset + inJoints.y] +
            inWeights.z * jointMatrices[jointOffset + inJoints.z] +
            inWeights.w * jointMatrices[jointOffset + inJoints.w];
        localPos = skinMat * localPos;
    }

    vec4 worldPos = model * localPos;
    if ((pc.featureFlags & 256u) != 0u) {
        worldPos.xyz = applyFoliageWindOffset(worldPos.xyz, inPosition.y, view.windParams,
                                              (pc.featureFlags & 8192u) != 0u, view.gustParams.x);
    }

    vUV = inUV;
    vColor = inColor * pc.baseColor * inInstBaseColorTint;

    if (pc.shadowMatrixSpace == 1u) {
        gl_Position = view.shadowLightMatrices[min(pc.shadowCascadeIdx, 3u)] * worldPos;
    } else {
        gl_Position = view.lightSpaceMatrices[min(pc.shadowCascadeIdx, 2u)] * worldPos;
    }
}
