// Phase 57.0 — Screen Space Vignette Effect
//
// Smoothly darkens the edges of the screen based on the distance from the center.

vec3 applyVignette(vec3 color, vec2 uv, float strength, float radius) {
    if (strength <= 0.0) return color;

    // Convert UV to -1..1 range
    vec2 p = uv * 2.0 - 1.0;
    
    // Distance from the center of the screen
    float dist = length(p);
    
    // Smoothstep creates a smooth falloff towards the edges
    // The radius controls where the falloff begins, and strength controls the intensity
    float vignette = smoothstep(radius, radius - max(strength, 0.001) * 1.5, dist);
    
    return mix(color * vignette, color, 1.0 - strength);
}
