// lib/postfx_underwater.glsl
// Phase 71.0 — Screen Space Underwater Distortion Effect

vec2 applyUnderwaterUV(vec2 uv, float strength, float speed, float scale, float time) {
    // Basic sine wave UV distortion
    float waveX = sin(uv.y * scale + time * speed) * 0.01 * strength;
    float waveY = cos(uv.x * scale + time * speed * 1.2) * 0.01 * strength;
    return uv + vec2(waveX, waveY);
}

vec3 applyUnderwaterColor(vec3 color, float strength) {
    // Deep sea tint (absorbs red light first, leaves green and blue)
    vec3 underwaterTint = vec3(0.1, 0.5, 0.8);
    
    // Apply Beer-Lambert law approximation or simply mix the tint
    vec3 tintedColor = mix(color, color * underwaterTint, strength);
    
    // Slight desaturation and contrast reduction to simulate murky water
    float luma = dot(tintedColor, vec3(0.2126, 0.7152, 0.0722));
    vec3 desaturated = mix(tintedColor, vec3(luma), 0.3 * strength);
    
    return desaturated;
}
