// shaders/lib/postfx_lensfrost.glsl
// Phase 35.0 — Screen Space Lens Frost Effect
// Simulates freezing temperatures by overlaying procedural frost/ice crystals
// accumulating from the corners of the lens towards the center.

// Simple pseudo-random hash
float frost_hash(vec2 p) {
    vec3 p3  = fract(vec3(p.xyx) * .1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

// 2D Noise
float frost_noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f*f*(3.0-2.0*f);
    return mix(mix(frost_hash(i + vec2(0.0,0.0)), frost_hash(i + vec2(1.0,0.0)), u.x),
               mix(frost_hash(i + vec2(0.0,1.0)), frost_hash(i + vec2(1.0,1.0)), u.x), u.y);
}

// FBM for ice crystals
float frost_fbm(vec2 p) {
    float v = 0.0;
    float a = 0.5;
    mat2 rot = mat2(0.866, -0.5, 0.5, 0.866);
    for (int i = 0; i < 4; ++i) {
        v += a * frost_noise(p);
        p = rot * p * 2.0 + vec2(100.0);
        a *= 0.5;
    }
    return v;
}

vec3 applyLensFrost(vec3 color, vec2 uv, float strength, float scale) {
    // Distance from center for vignette mask
    vec2 cuv = uv - 0.5;
    float dist = dot(cuv, cuv) * 4.0; // 0 at center, 1 at edges

    // Frost noise
    float f = frost_fbm(uv * scale);
    f = smoothstep(0.2, 0.8, f);

    // Combine noise and distance to create a frost mask growing from the edges
    // High strength pushes the mask inward.
    float frostMask = smoothstep(1.0 - strength, 1.3 - strength, dist * (f + 0.5));
    frostMask = clamp(frostMask, 0.0, 1.0);

    // Icy blue tint
    vec3 frostColor = vec3(0.7, 0.9, 1.2) * 1.5;

    // Apply frost with an additive/mix combination
    return mix(color, color + frostColor * 0.5, frostMask) * mix(1.0, 0.8, frostMask) + frostColor * frostMask * 0.2;
}
