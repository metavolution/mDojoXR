// Phase 44.0 — Screen Space TV Static
#ifndef MGFX_POSTFX_TVSTATIC_GLSL
#define MGFX_POSTFX_TVSTATIC_GLSL

// Generate white noise based on UV and time
float hashTvStatic(vec2 p) {
    return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453);
}

// Apply TV static noise to the color
vec3 applyTvStatic(vec3 color, vec2 uv, float strength, float time) {
    // Generate a pseudo-random noise value
    // Modulate time slightly to avoid static pattern
    vec2 seed = uv + fract(time);
    float noise = hashTvStatic(seed);
    
    // Convert noise to a white static layer
    vec3 staticColor = vec3(noise);
    
    // Mix the original color with the static based on strength
    // Clamp strength to 1.0 to avoid completely blowing out the color
    return mix(color, staticColor, min(strength, 1.0));
}

#endif // MGFX_POSTFX_TVSTATIC_GLSL
