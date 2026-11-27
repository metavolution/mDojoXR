// shaders/lib/postfx_technicolor.glsl
// Phase 65.0 — Screen Space Technicolor (3-Strip) Stylization Effect

// Simulates the classic 3-strip Technicolor film process, characterized by
// highly saturated reds and greens and a distinct, rich contrast.
// The effect separates the image into red, green, and blue records,
// simulates the dye transfer process, and recombines them.
vec3 applyTechnicolor(vec3 color, float strength) {
    // Technicolor 3-strip simulation matrix approximations
    // Extract color records (simulating the red, green, and blue sensitive film strips)
    // and then recombine them as dyes.
    vec3 tc;
    
    // Calculate luma
    float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
    
    // Apply a slight contrast bump to the base luma
    luma = smoothstep(0.0, 1.0, luma);
    
    // Separate into color records (Red/Orange, Green, Blue/Cyan)
    vec3 redRecord = color * vec3(1.0, 0.0, 0.0);
    vec3 greenRecord = color * vec3(0.0, 1.0, 0.0);
    vec3 blueRecord = color * vec3(0.0, 0.0, 1.0);
    
    // Mix the channels to simulate the dye transfer (cyan, magenta, yellow dyes)
    tc.r = color.r + color.g * 0.1;
    tc.g = color.g + color.r * 0.1;
    tc.b = color.b;
    
    // Boost saturation and contrast for that vivid 3-strip look
    vec3 saturated = mix(vec3(luma), tc, 1.5);
    
    // Apply a subtle color grading matrix typical of vintage Technicolor
    mat3 tcMatrix = mat3(
        1.1, -0.1, 0.0,
        -0.1, 1.1, 0.0,
        0.0, -0.1, 1.1
    );
    
    vec3 finalColor = clamp(tcMatrix * saturated, 0.0, 1.0);
    
    return mix(color, finalColor, strength);
}
