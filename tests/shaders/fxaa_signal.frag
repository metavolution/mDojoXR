#version 460
#extension GL_GOOGLE_include_directive : require
#include "lib/scene_coverage.glsl"
#include "lib/tonemap.glsl"
layout(set = 0, binding = 0) uniform sampler2D hdrColor;
layout(push_constant) uniform Input {
    vec4 bloomExposure;
    vec4 background;
    float strength;
    float subpix;
    int curve;
} inputData;
layout(location = 0) out vec4 outColor;
struct Settings {
    float fxaaStrength;
    float fxaaEdgeThreshold;
    float fxaaEdgeThresholdMin;
    float fxaaSubpix;
} settings;
struct Push { float exposure; int curveId; } pc;
struct Exposure { float currentExposure; } exposureData;
// Production defines the same hook using its analytical background resolver.
vec3 fxaaBackgroundRadiance(vec2 uv) { return inputData.background.rgb; }
#include "lib/postfx_fxaa.glsl"
void main() {
    settings = Settings(inputData.strength, 0.166, 0.0833, inputData.subpix);
    pc = Push(inputData.bloomExposure.w, inputData.curve);
    exposureData = Exposure(1.0);
    vec2 invSize = 1.0 / vec2(textureSize(hdrColor, 0));
    vec2 uv = vec2(3.0 * floor(gl_FragCoord.x) + 1.5, 1.5) * invSize;
    vec3 center = compositeSceneBackground(texture(hdrColor, uv), inputData.background.rgb);
    vec3 linear = (center + inputData.bloomExposure.rgb) * pc.exposure;
    outColor = vec4(applyFXAANonSkyWithBloom(linear, center, uv, inputData.bloomExposure.rgb, invSize), 1.0);
}
