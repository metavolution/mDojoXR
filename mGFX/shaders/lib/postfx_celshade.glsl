// shaders/lib/postfx_celshade.glsl
// Phase 50.0 — Screen Space Cel Shading Stylization Effect
// Included in post.frag

#ifndef MGFX_SHADERS_LIB_POSTFX_CELSHADE_GLSL
#define MGFX_SHADERS_LIB_POSTFX_CELSHADE_GLSL

vec3 celshade_rgb2hsv(vec3 c) {
    vec4 K = vec4(0.0, -1.0 / 3.0, 2.0 / 3.0, -1.0);
    vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g));
    vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r));

    float d = q.x - min(q.w, q.y);
    float e = 1.0e-10;
    return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x);
}

vec3 celshade_hsv2rgb(vec3 c) {
    vec4 K = vec4(1.0, 2.0 / 3.0, 1.0 / 3.0, 3.0);
    vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
    return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
}

vec3 applyCelShading(vec3 color, float levels, float strength) {
    if (strength <= 0.0) return color;
    
    // Convert to HSV
    vec3 hsv = celshade_rgb2hsv(color);
    
    // Quantize Value (brightness)
    float levelsScaled = max(2.0, levels);
    hsv.z = floor(hsv.z * levelsScaled) / levelsScaled;
    
    // Convert back to RGB
    vec3 quantizedColor = celshade_hsv2rgb(hsv);
    
    return mix(color, quantizedColor, strength);
}

#endif // MGFX_SHADERS_LIB_POSTFX_CELSHADE_GLSL
