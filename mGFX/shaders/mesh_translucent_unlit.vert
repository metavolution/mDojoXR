// Strict full-instance translucent-unlit direct family. Canonical storage
// remains Vertex96 / InstanceData112; only position, RGBA color, placement,
// and additive emission enter the shader. DrawQueue routes deformation,
// compact instances, and caller render-mode overrides to Core.
#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_multiview : enable
#include "lib/mesh_visibility.glsl"
//!variant MGFX_INLINE_UNLIT_MATERIAL=1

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

// Keep RGBA color and additive emission interpolation before fragment clamping,
// matching mesh.frag's translucent unlit path.
layout(location = 0) out vec4 vColor;
layout(location = 1) out float vInstEmission;

void main() {
    mat4 instModel = mat4(inInstModel0, inInstModel1, inInstModel2, inInstModel3);
    mat4 model = pc.modelMatrix * instModel;
    vec4 worldPos = model * vec4(inPosition, 1.0);
    vColor = inColor * pc.baseColor * inInstBaseColorTint;
    vInstEmission = inInstPbrOverride.w;
    uint visibilityFlags = pc.featureFlags;
#ifdef MGFX_INLINE_UNLIT_MATERIAL
    visibilityFlags = inlineUnlitVisibilityFlags(pc.extraData.w);
#endif
    mat4 activeVP = (gl_ViewIndex != 0) ? view.rightViewProjection : view.viewProjection;
    gl_Position = applyMeshVisibility(activeVP * worldPos, visibilityFlags);
}
