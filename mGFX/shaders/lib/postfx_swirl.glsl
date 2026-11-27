// Phase 55.0 — Screen Space Swirl Distortion Effect
//
// Applies a radial twist to the UV coordinates around the center of the screen.

vec2 applySwirl(vec2 uv, float strength, float radius, float angle) {
    vec2 center = vec2(0.5, 0.5);
    vec2 dir = uv - center;
    float dist = length(dir);
    
    // Smooth falloff from the center out to the radius
    float falloff = smoothstep(radius, 0.0, dist);
    
    // Calculate the twist amount
    float currentAngle = angle * strength * falloff;
    
    float s = sin(currentAngle);
    float c = cos(currentAngle);
    mat2 rot = mat2(c, -s, s, c);
    
    return center + rot * dir;
}
