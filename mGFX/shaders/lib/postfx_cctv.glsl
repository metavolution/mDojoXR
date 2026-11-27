// postfx_cctv.glsl
// Phase 72.0: Screen Space CCTV / Security Camera Stylization Effect

vec3 applyCCTV(vec3 color, vec2 uv, float time, float strength, float scanlineDensity) {
    if (strength <= 0.0) return color;

    // 1. Desaturate to a monochrome / slightly green tint
    float luma = dot(color, vec3(0.299, 0.587, 0.114));
    vec3 cctvTint = vec3(0.6, 1.0, 0.6) * luma;
    
    // Heighten contrast slightly
    cctvTint = smoothstep(0.0, 1.0, cctvTint);

    vec3 outColor = mix(color, cctvTint, strength);

    // 2. Add scanlines
    float scanline = sin(uv.y * scanlineDensity - time * 5.0);
    scanline = smoothstep(-1.0, 1.0, scanline);
    outColor *= mix(1.0, 0.7 + 0.3 * scanline, strength);

    // 3. Add heavy luma grain (white noise)
    float noise = fract(sin(dot(uv + fract(time), vec2(12.9898, 78.233))) * 43758.5453);
    outColor += mix(0.0, (noise - 0.5) * 0.2, strength);

    // 4. Blinking REC dot in the top right corner
    // Assuming 16:9 aspect ratio approx for screen space distance
    vec2 aspectUV = vec2(uv.x * 1.777, uv.y);
    vec2 recCenter = vec2(1.777 - 0.1, 0.9);
    float recDist = length(aspectUV - recCenter);
    
    // Blink every 1 second (1.0 Hz)
    float blink = step(0.5, fract(time));
    
    // Draw red dot, smooth edges
    float dotMask = 1.0 - smoothstep(0.015, 0.02, recDist);
    outColor = mix(outColor, vec3(1.0, 0.1, 0.1), dotMask * blink * strength);

    // Clamp to valid range
    return clamp(outColor, 0.0, 1.0);
}
