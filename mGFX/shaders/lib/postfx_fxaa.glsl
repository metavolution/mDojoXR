// FXAA-Lite: perceptual contrast detection with a bounded HDR spatial filter.
// post.frag supplies hdrColor, settings, pc, exposureData, dispatchTonemap and
// fxaaBackgroundRadiance. Scene RGB is accumulated over coverage alpha.
#ifndef MGFX_SHADERS_LIB_POSTFX_FXAA_GLSL
#define MGFX_SHADERS_LIB_POSTFX_FXAA_GLSL

// Rec.709 luminance in the linear-sRGB scene color space.
const vec3 kFxaaLumaCoef = vec3(0.2126, 0.7152, 0.0722);

vec3 fxaaSceneRadiance(vec2 uv) {
    vec4 scene = texture(hdrColor, uv);
    // Opaque interior taps require neither depth nor background reconstruction.
    if (scene.a < 0.9999) {
        return compositeSceneBackground(scene, fxaaBackgroundRadiance(uv));
    }
    return scene.rgb;
}

float fxaaContrastLuma(vec3 radiance, float exposureScale) {
    float luma = dot(max(radiance, vec3(0.0)), kFxaaLumaCoef) * exposureScale;
    // One scalar compression per tap, used identically for center and neighbors.
    // This proxy only selects filtering; it is never blended into output RGB.
    return luma / (1.0 + luma);
}

vec3 applyFXAANonSkyWithBloom(vec3 centerLinear, vec3 centerHdr, vec2 uv,
                             vec3 centerBloom, vec2 invHdrSize) {
    if (settings.fxaaStrength <= 0.0) return dispatchTonemap(centerLinear, pc.curveId);
    float exposureScale = pc.exposure * exposureData.currentExposure;
    vec3 hdrN = fxaaSceneRadiance(uv + vec2(0.0, -invHdrSize.y));
    vec3 hdrS = fxaaSceneRadiance(uv + vec2(0.0,  invHdrSize.y));
    vec3 hdrE = fxaaSceneRadiance(uv + vec2( invHdrSize.x, 0.0));
    vec3 hdrW = fxaaSceneRadiance(uv + vec2(-invHdrSize.x, 0.0));
    // The bloom ladder is lower frequency than this one-pixel kernel. Reuse
    // center bloom for all taps, without additional bloom/depth texture reads.
    float lumaC = fxaaContrastLuma(centerHdr + centerBloom, exposureScale);
    float lumaN = fxaaContrastLuma(hdrN + centerBloom, exposureScale);
    float lumaS = fxaaContrastLuma(hdrS + centerBloom, exposureScale);
    float lumaE = fxaaContrastLuma(hdrE + centerBloom, exposureScale);
    float lumaW = fxaaContrastLuma(hdrW + centerBloom, exposureScale);
    float lumaMin = min(lumaC, min(min(lumaN, lumaS), min(lumaE, lumaW)));
    float lumaMax = max(lumaC, max(max(lumaN, lumaS), max(lumaE, lumaW)));
    float range = lumaMax - lumaMin;
    float thresh = max(settings.fxaaEdgeThresholdMin, lumaMax * settings.fxaaEdgeThreshold);
    if (range <= max(thresh, 0.0)) return dispatchTonemap(centerLinear, pc.curveId);

    // Select a half-texel sample across the stronger edge gradient.
    float horizLap = abs(lumaW + lumaE - 2.0 * lumaC);
    float vertLap = abs(lumaN + lumaS - 2.0 * lumaC);
    bool isHoriz = vertLap >= horizLap;
    float lumaA = isHoriz ? lumaN : lumaW;
    float lumaB = isHoriz ? lumaS : lumaE;
    vec2 axisOff = isHoriz ? vec2(0.0, invHdrSize.y) : vec2(invHdrSize.x, 0.0);
    vec2 offset = (abs(lumaA - lumaC) > abs(lumaB - lumaC)) ? -axisOff * 0.5 : axisOff * 0.5;
    vec3 edgeHdr = fxaaSceneRadiance(uv + offset);

    float lumaAvg = 0.25 * (lumaN + lumaS + lumaE + lumaW);
    float subBlend = clamp(abs(lumaAvg - lumaC) / max(range, 1e-5), 0.0, 1.0);
    subBlend = subBlend * subBlend * (3.0 - 2.0 * subBlend);
    subBlend *= clamp(settings.fxaaSubpix, 0.0, 1.0);
    vec3 neighborHdr = 0.25 * (hdrN + hdrS + hdrE + hdrW);
    // Spatial averaging occurs in scene-linear HDR. Only one extra selected
    // tone-map evaluation is needed, and every output color uses that curve.
    vec3 filtered = dispatchTonemap((mix(edgeHdr, neighborHdr, subBlend) + centerBloom)
                                    * exposureScale, pc.curveId);
    // Full-strength edges do not consume the mapped center. Defer it until
    // needed, preserving display-space interpolation for fractional strength.
    if (settings.fxaaStrength >= 1.0) return filtered;
    return mix(dispatchTonemap(centerLinear, pc.curveId), filtered,
               clamp(settings.fxaaStrength, 0.0, 1.0));
}

#endif // MGFX_SHADERS_LIB_POSTFX_FXAA_GLSL
