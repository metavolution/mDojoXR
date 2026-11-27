// shaders/lib/postfx_halftone.glsl — Phase 26.0 Comic Book / Halftone Print Effect
// Simulates CMYK or monochrome halftone dots used in offset printing and comic books.

// Luma conversion standard
float halftoneLuma(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

vec3 applyHalftone(vec3 linearColor, vec2 uv, float strength, float scale) {
    if (strength <= 0.0) return linearColor;
    
    // Determine screen position for dots
    vec2 screenPos = uv * vec2(1920.0, 1080.0); // Arbitrary scale factor based on standard res
    vec2 st = screenPos * scale;
    
    // Rotation matrix for classic 45 degree halftone screen
    float angle = 0.785398; // 45 degrees in radians
    float s = sin(angle);
    float c = cos(angle);
    mat2 rot = mat2(c, -s, s, c);
    
    vec2 rotatedUV = rot * st;
    
    // Pattern generation (dots)
    // 0.5 offset so circles are centered
    vec2 gridUV = fract(rotatedUV) - 0.5;
    float dist = length(gridUV);
    
    // Get brightness of the underlying image
    float brightness = halftoneLuma(linearColor);
    
    // The radius of the dot is inversely proportional to brightness (darker = bigger dot)
    // We smoothstep to get antialiased dot edges
    float radius = 0.707 * (1.0 - brightness); 
    
    // Anti-aliased circle
    // fwidth gives us the derivative to compute a perfect anti-aliasing edge width
    float edge = fwidth(dist);
    float dotPattern = smoothstep(radius - edge, radius + edge, dist);
    
    // Mix the original color with the black dots
    // The dots are black (0.0) on a white background (1.0)
    // But we multiply with the original color to keep it tinted, or just apply it as an intensity multiplier
    vec3 halftoneColor = linearColor * dotPattern;
    
    return mix(linearColor, halftoneColor, strength);
}
