// shaders/lib/postfx_cas.glsl — Contrast Adaptive Sharpening (Phase 19.0)
//
// A single-pass approximation of FidelityFX CAS applied to the linear HDR
// signal before tonemapping. Sharpens the image by evaluating local contrast
// and applying a negative laplacian where contrast is low, avoiding ringing
// artifacts on high-contrast edges.

#ifndef MGFX_SHADERS_LIB_POSTFX_CAS_GLSL
#define MGFX_SHADERS_LIB_POSTFX_CAS_GLSL

vec3 applyCAS(vec3 centerLinear, vec2 uv) {
    if (settings.sharpenStrength <= 0.0) return centerLinear;

    vec2 texelSize = 1.0 / vec2(textureSize(hdrColor, 0));
    
    // Fetch neighbors from the linear HDR target (without post-fx like bloom or fog, 
    // which is acceptable since we primarily want to sharpen base geometry and texture details)
    float expFactor = pc.exposure * exposureData.currentExposure;
    vec3 n = texture(hdrColor, uv + vec2(0.0, -texelSize.y)).rgb * expFactor;
    vec3 s = texture(hdrColor, uv + vec2(0.0, texelSize.y)).rgb * expFactor;
    vec3 w = texture(hdrColor, uv + vec2(-texelSize.x, 0.0)).rgb * expFactor;
    vec3 e = texture(hdrColor, uv + vec2(texelSize.x, 0.0)).rgb * expFactor;
    
    vec3 mn = min(min(min(n, s), min(w, e)), centerLinear);
    vec3 mx = max(max(max(n, s), max(w, e)), centerLinear);
    
    // Contrast adaptive weight
    vec3 rcpMx = vec3(1.0) / (mx + vec3(1e-5));
    // The CAS formula checks how close we are to the bounds (0 and max)
    // We approximate the upper bound as a relative max to prevent ringing
    vec3 amp = clamp(min(mn, 2.0 * mx - mx) * rcpMx, 0.0, 1.0); // Simplified relative bounds
    
    amp = sqrt(amp);
    
    // Sharpness controls the negative weight of neighbors.
    // -0.125 is a slight sharpen, -0.2 is maximum sharpen before the center weight flips.
    float sharpness = mix(-0.125, -0.2, clamp(settings.sharpenStrength, 0.0, 1.0));
    vec3 w_cas = amp * sharpness;
    vec3 rcpWeight = vec3(1.0) / (1.0 + 4.0 * w_cas);
    
    vec3 sharpened = (n * w_cas + s * w_cas + w * w_cas + e * w_cas + centerLinear) * rcpWeight;
    
    // Mix based on strength
    return mix(centerLinear, sharpened, clamp(settings.sharpenStrength, 0.0, 1.0));
}

#endif // MGFX_SHADERS_LIB_POSTFX_CAS_GLSL
