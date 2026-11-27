// shaders/lib/postfx_drunkvision.glsl
// Phase 66.0 — Screen Space Drunk / Double Vision Stylization Effect

vec2 applyDrunkVisionUV(vec2 uv, float strength, float speed, float time) {
    float t = time * speed;
    // Oscillate UVs to create a swaying, double-vision effect
    uv.x += sin(uv.y * 10.0 + t) * 0.02 * strength;
    uv.y += cos(uv.x * 10.0 + t) * 0.02 * strength;
    return uv;
}

vec3 applyDrunkVisionColor(vec3 color, sampler2D hdrTarget, vec2 baseUV, float strength, float speed, float time) {
    float t = time * speed;
    
    // Separate RGB channels slightly based on the wobble
    vec2 offset = vec2(sin(t * 1.5), cos(t * 1.2)) * 0.01 * strength;
    
    float r = texture(hdrTarget, baseUV + offset).r;
    float g = color.g;
    float b = texture(hdrTarget, baseUV - offset).b;
    
    return vec3(r, g, b);
}
