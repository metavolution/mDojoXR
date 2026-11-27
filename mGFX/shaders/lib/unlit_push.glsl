#ifndef MGFX_UNLIT_PUSH_GLSL
#define MGFX_UNLIT_PUSH_GLSL
// Same 112-byte declaration as the canonical full-instance vertex shaders.
layout(push_constant, std430) uniform Push {
    mat4 modelMatrix;
    vec4 baseColor;
    uint renderMode;
    uint shadowCascadeIdx;
    uint shadowMatrixSpace;
    uint featureFlags;
    vec4 extraData;
} pc;
#endif
