#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inColor;
layout(location = 4) in vec4 inTangent;

layout(location = 5) in vec4 inInstModel0;
layout(location = 6) in vec4 inInstModel1;
layout(location = 7) in vec4 inInstModel2;
layout(location = 8) in vec4 inInstModel3;
layout(location = 9) in vec4 inInstBaseColorTint;
layout(location = 10) in vec4 inInstPbrOverride;
layout(location = 11) in uvec4 inJoints;
layout(location = 12) in vec4 inWeights;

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
} view;

layout(push_constant) uniform PushConstants {
    mat4 modelMatrix;
    vec4 baseColor;
    uint renderMode;
    uint shadowCascadeIdx;
    uint shadowMatrixSpace;
    uint featureFlags;
} push;

layout(location = 0) out vec3 outWorldPos;

void main() {
    mat4 instanceModel = mat4(inInstModel0, inInstModel1, inInstModel2, inInstModel3);
    mat4 finalModel = push.modelMatrix * instanceModel;
    vec4 worldPos = finalModel * vec4(inPosition, 1.0);
    outWorldPos = worldPos.xyz;
    gl_Position = view.viewProjection * worldPos;
}
