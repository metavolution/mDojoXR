// shaders/lib/postfx_orton.glsl
// Phase 61.0 — Screen Space Dream / Soft Focus (Orton Effect)
// Applies a bloom-like blur and blends it via Screen blend mode to create a dreamy, soft-focus look.

vec3 applyOrtonEffect(vec3 color, vec2 uv, float strength) {
    // Simple 9-tap gaussian blur for the Orton base
    vec2 texelSize = 1.0 / vec2(textureSize(hdrColor, 0));
    vec3 blur = vec3(0.0);
    float weights[5] = float[](0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216);
    
    blur += texture(hdrColor, uv).rgb * weights[0];
    for (int i = 1; i < 5; ++i) {
        blur += texture(hdrColor, uv + vec2(texelSize.x * float(i), 0.0)).rgb * weights[i];
        blur += texture(hdrColor, uv - vec2(texelSize.x * float(i), 0.0)).rgb * weights[i];
        blur += texture(hdrColor, uv + vec2(0.0, texelSize.y * float(i))).rgb * weights[i];
        blur += texture(hdrColor, uv - vec2(0.0, texelSize.y * float(i))).rgb * weights[i];
    }
    
    // Screen blend mode: 1 - (1 - a)(1 - b)
    vec3 screenBlend = 1.0 - (1.0 - color) * (1.0 - blur);
    
    return mix(color, screenBlend, strength);
}
