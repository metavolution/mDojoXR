// shaders/lib/postfx_hologram.glsl
// Phase 37.0 — Screen Space Hologram Effect

vec3 applyHologram(vec3 color, vec2 uv, float strength, float scanlineDensity, float scanlineSpeed, float flicker, float time) {
    // Hologram chromatic aberration / channel separation
    float rgbShift = 0.005 * strength;
    vec3 hologramColor;
    hologramColor.r = texture(hdrColor, uv + vec2(rgbShift, 0.0)).r;
    hologramColor.g = color.g;
    hologramColor.b = texture(hdrColor, uv - vec2(rgbShift, 0.0)).b;
    
    // Scanlines
    float scanline = sin((uv.y - time * scanlineSpeed) * scanlineDensity) * 0.5 + 0.5;
    // Sharpen scanline
    scanline = smoothstep(0.1, 0.9, scanline);
    
    // Flicker noise
    float noise = fract(sin(dot(vec2(time, time), vec2(12.9898,78.233))) * 43758.5453);
    float flickerMix = 1.0 - flicker * noise;

    // Apply scanline and flicker
    vec3 result = hologramColor * (0.5 + 0.5 * scanline) * flickerMix;
    
    // Add blue/cyan tint to sell the hologram look
    vec3 tint = vec3(0.2, 0.8, 1.0);
    result = mix(result, result * tint * 2.0, strength);

    return mix(color, result, strength);
}
