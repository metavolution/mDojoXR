// shaders/lib/postfx_heathaze.glsl
// Screen Space Heat Haze / Mirage Effect (Phase 33.0)
// Procedurally distorts screen UVs using scrolling simplex/voronoi noise to simulate heat shimmer
// or underwater optical refraction.

#ifndef MGFX_POSTFX_HEATHAZE_GLSL
#define MGFX_POSTFX_HEATHAZE_GLSL

// A simple 2D hash for noise
vec2 hash22_hh(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * vec3(.1031, .1030, .0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.xx + p3.yz) * p3.zy) * 2.0 - 1.0;
}

// Simple 2D Perlin-style noise
float perlinNoise_hh(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(dot(hash22_hh(i + vec2(0.0, 0.0)), f - vec2(0.0, 0.0)),
                   dot(hash22_hh(i + vec2(1.0, 0.0)), f - vec2(1.0, 0.0)), u.x),
               mix(dot(hash22_hh(i + vec2(0.0, 1.0)), f - vec2(0.0, 1.0)),
                   dot(hash22_hh(i + vec2(1.0, 1.0)), f - vec2(1.0, 1.0)), u.x), u.y);
}

// Apply Heat Haze distortion to UV coordinates
vec2 applyHeatHaze(vec2 uv, float strength, float scale, float speed, float time) {
    if (strength <= 0.0) return uv;
    
    // Create two scrolling layers of noise
    vec2 scroll1 = vec2(0.0, -time * speed);
    vec2 scroll2 = vec2(time * speed * 0.7, -time * speed * 1.3);
    
    float n1 = perlinNoise_hh(uv * scale + scroll1);
    float n2 = perlinNoise_hh(uv * scale * 1.5 + scroll2);
    
    // Combine noise and scale by strength
    vec2 distortion = vec2(n1, n2) * strength;
    
    return uv + distortion;
}

#endif // MGFX_POSTFX_HEATHAZE_GLSL
