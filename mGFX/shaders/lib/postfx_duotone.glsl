#ifndef POSTFX_DUOTONE_GLSL
#define POSTFX_DUOTONE_GLSL

// Phase 58.0 — Screen Space Duotone / Gradient Map Stylization Effect
// Maps display-linear luminance to a custom two-color gradient.

#if !MGFX_POST_DUOTONE_LINEAR
vec3 applyDuotone(vec3 color, vec3 colorHigh, vec3 colorLow, float strength) {
    // Calculate relative luminance using Rec. 709 luma coefficients
    float luminance = dot(color, vec3(0.2126, 0.7152, 0.0722));
    
    // Map luminance to the gradient
    // We apply a smoothstep to give it more "pop" towards the edges
    float t = smoothstep(0.0, 1.0, luminance);
    
    vec3 duotoneColor = mix(colorLow, colorHigh, t);
    
    // Mix the stylized color back with the original color based on strength
    return mix(color, duotoneColor, strength);
}
#else
// The linear curve intentionally differs from the experimental smoothstep.
// Clamp the gradient coordinate even when mapped color is outside [0, 1].
vec3 applyDuotoneLinear(vec3 color, vec3 colorHigh, vec3 colorLow, float strength) {
    float luminance = dot(color, vec3(0.2126, 0.7152, 0.0722));
    float t = clamp(luminance, 0.0, 1.0);
    return mix(color, mix(colorLow, colorHigh, t), strength);
}
#endif

#endif
