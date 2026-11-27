// Observation stages for the direct and composed variants of post.frag.
// These functions do not evaluate the whole post stack: callers retain the
// ordering of scene effects between exposure, grading and display mapping.
//
// Post-scoped dependencies, declared before inclusion:
//   view / atmos / pc / settings / exposureData resource blocks;
//   sampleAnalyticalSky from atmosphere.glsl and dispatchTonemap from tonemap.glsl.
// Output is transfer-unencoded. Final attachment/software encoding stays in main.

#ifndef MGFX_SHADERS_LIB_POSTFX_OBSERVATION_GLSL
#define MGFX_SHADERS_LIB_POSTFX_OBSERVATION_GLSL

#include "postfx_common.glsl"
#include "postfx_colorgrading.glsl"

#include "scene_background.glsl"

// Call only for background depth. Scene alpha accumulates coverage: opaque and
// procedural backgrounds are complete, scalar media stores 1-T, and additive
// mist contributes its named mean-RGB opacity approximation. Add unresolved sky
// exactly once, after the already-integrated scene radiance.
vec3 composePostBackground(vec3 sceneRadiance, float coverage, vec2 sceneUV) {
    return sceneBackgroundRadiance(sceneUV) * (1.0 - clamp(coverage, 0.0, 1.0))
         + sceneRadiance;
}

vec3 exposePostRadiance(vec3 sceneRadiance) {
    return sanitizeLinear(sceneRadiance * pc.exposure * exposureData.currentExposure);
}

vec3 gradePostRadiance(vec3 linear) {
    return sanitizeLinear(applyColorGrading(
        linear,
        settings.colorGradingSlope.rgb,
        settings.colorGradingOffset.rgb,
        settings.colorGradingPower.rgb,
        settings.colorGradingSaturation,
        settings.colorGradingStrength));
}

// Preserve the authored scene-coordinate vignette in both composition paths.
// The output-grid AA filter observes the resulting vignette in the same image.
vec3 mapPostRadiance(vec3 linear, vec2 sceneUV) {
    return dispatchTonemap(linear, pc.curveId) * vignetteFactor(sceneUV);
}

#endif // MGFX_SHADERS_LIB_POSTFX_OBSERVATION_GLSL
