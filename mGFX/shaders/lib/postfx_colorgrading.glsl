// shaders/lib/postfx_colorgrading.glsl
// Phase 18.0 — Cinematic Color Grading (ASC CDL)
//
// The American Society of Cinematographers Color Decision List (ASC CDL)
// defines a standard format for basic primary color grading.
// Equation: out = (in * slope + offset) ^ power
// Saturation is applied afterwards: luma = dot(out, W), out = luma + sat * (out - luma)

#ifndef MGFX_POSTFX_COLORGRADING_GLSL
#define MGFX_POSTFX_COLORGRADING_GLSL

vec3 applyColorGrading(vec3 color, vec3 slope, vec3 offset, vec3 power, float saturation, float strength) {
    if (strength <= 0.0) return color;

    // Apply ASC CDL formula
    vec3 graded = pow(max(color * slope + offset, vec3(0.0)), power);
    
    // Apply saturation
    vec3 lumaWeights = vec3(0.2126, 0.7152, 0.0722);
    float luma = dot(graded, lumaWeights);
    graded = mix(vec3(luma), graded, saturation);

    return mix(color, graded, strength);
}

#endif // MGFX_POSTFX_COLORGRADING_GLSL
