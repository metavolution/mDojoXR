// lib/postfx_selectivecolor.glsl
// Phase 41.0 — Screen Space Selective Color (Color Isolation / Sin City Effect)

#ifndef MGFX_SHADERS_LIB_POSTFX_SELECTIVECOLOR_GLSL
#define MGFX_SHADERS_LIB_POSTFX_SELECTIVECOLOR_GLSL

vec3 rgb2hsv(vec3 c) {
    vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
    vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g));
    vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r));

    float d = q.x - min(q.w, q.y);
    float e = 1.0e-10;
    return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x);
}

vec3 applySelectiveColor(vec3 color, vec3 targetColor, float strength, float tolerance) {
    if (strength <= 0.0) return color;

    // Convert both to HSV to compare hue
    vec3 hsvColor = rgb2hsv(color);
    vec3 hsvTarget = rgb2hsv(targetColor);

    // Calculate hue difference (handling circular nature of hue)
    float hueDiff = abs(hsvColor.x - hsvTarget.x);
    hueDiff = min(hueDiff, 1.0 - hueDiff);

    // Create a mask based on tolerance (0.0 = exact match, 1.0 = everything matches)
    // We want soft transitions
    float mask = smoothstep(tolerance, tolerance * 0.5, hueDiff);

    // Fallback: If target color is effectively grayscale, or pixel is very dark/desaturated,
    // we should be careful. But standard Sin City effect ignores saturation in the mask.
    // To make it robust, we also check saturation so pure whites/blacks don't accidentally match a hue.
    mask *= smoothstep(0.05, 0.15, hsvColor.y); // Must have some saturation to count

    // Perceptual luminance for the desaturated background
    float luminance = dot(color, vec3(0.2126, 0.7152, 0.0722));
    vec3 grayscale = vec3(luminance);

    // Blend between grayscale and original color based on the mask
    vec3 isolatedColor = mix(grayscale, color, mask);

    // Finally blend based on effect strength
    return mix(color, isolatedColor, strength);
}

#endif // MGFX_SHADERS_LIB_POSTFX_SELECTIVECOLOR_GLSL
