// Resolve complete display-linear composition to the presentation target.
// This separate shader keeps static descriptor use to settings and the image.
#version 460

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

// Prefix matches PostProcessSettingsUBO and mobile/post_quest.frag.
layout(set = 0, binding = 6, std140) uniform PostProcessSettings {
    float ssgiStrength;
    float ssgiRadius;
    int ssgiMaxSteps;
    int ssgiEnabled;
    float fxaaStrength;
    float fxaaEdgeThreshold;
    float fxaaEdgeThresholdMin;
    float fxaaSubpix;
} settings;
layout(set = 0, binding = 8) uniform sampler2D composedColor;

layout(constant_id = 1) const bool enable_fxaa = false;
layout(constant_id = 68) const bool enable_softwareSrgbEncode = false;
layout(constant_id = 69) const uint postStage = 2u;

#include "lib/output_encoding.glsl"
#include "lib/postfx_composed_fxaa.glsl"

void main() {
    vec3 color = (postStage == 2u && enable_fxaa)
        ? composedFxaa(vUV) : textureLod(composedColor, vUV, 0.0).rgb;
    outColor = vec4(encodePostOutput(color, enable_softwareSrgbEncode), 1.0);
}
