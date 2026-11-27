// lib/postfx_solarize.glsl
// Phase 70.0 — Screen Space Photographic Solarize (Sabattier) Effect

vec3 applySolarize(vec3 color, float strength, float threshold) {
    // Calculate relative luminance
    float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
    
    // Invert the color for areas above the threshold. We use a smoothstep
    // to provide a slightly softer transition at the threshold boundary
    // rather than a harsh mathematical clip, which looks more like 
    // natural film emulsion reversal.
    float factor = smoothstep(threshold - 0.05, threshold + 0.05, luma);
    vec3 inverted = 1.0 - color;
    
    vec3 solarized = mix(color, inverted, factor);
    
    // Blend with the original image based on user strength
    return mix(color, solarized, strength);
}
