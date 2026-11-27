// Dedicated analytic guide entry. Vertex color carries constant guide parameters;
// local XZ remains metric even when the adopted floor is placed in the scene.
#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_multiview : enable
#include "lib/mesh_visibility.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 3) in vec4 inColor;
layout(location = 5) in vec4 inInstModel0;
layout(location = 6) in vec4 inInstModel1;
layout(location = 7) in vec4 inInstModel2;
layout(location = 8) in vec4 inInstModel3;
layout(location = 9) in vec4 inInstBaseColorTint;
layout(location = 10) in vec4 inInstPbrOverride;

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

layout(location = 0) out vec2 vFloorPosition;
layout(location = 1) flat out vec4 vGuideParams;
layout(location = 2) out vec4 vTintEmission;

void main() {
    mat4 instModel = mat4(inInstModel0, inInstModel1, inInstModel2, inInstModel3);
    vFloorPosition = inPosition.xz;
    vGuideParams = inColor;
    vTintEmission = vec4(pc.baseColor.rgb * inInstBaseColorTint.rgb, inInstPbrOverride.w);
    mat4 activeVP = (gl_ViewIndex != 0) ? view.rightViewProjection : view.viewProjection;
    gl_Position = applyMeshVisibility(activeVP * pc.modelMatrix * instModel * vec4(inPosition, 1.0),
        inlineUnlitVisibilityFlags(pc.extraData.w));
}
