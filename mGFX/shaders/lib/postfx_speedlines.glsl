// shaders/lib/postfx_speedlines.glsl — Phase 34.0: Screen Space Speed Lines
// Simulates manga/anime style action lines rushing towards the center of the screen.

vec3 applySpeedLines(vec3 color, vec2 uv, float strength, vec4 speedColor, float time) {
    if (strength <= 0.0) return color;
    
    // Center the UVs
    vec2 dir = uv - vec2(0.5);
    float dist = length(dir);
    
    // Convert to polar coordinates for radial lines
    float angle = atan(dir.y, dir.x);
    
    // Create high-frequency noise based on the angle to generate lines
    // Add time to angle to make them spin slightly, or keep static and animate the phase
    float lineNoise = fract(sin(angle * 43.0 + time * 10.0) * 43758.5453123);
    
    // Second layer of noise for more variation
    float lineNoise2 = fract(sin(angle * 12.0 - time * 5.0) * 12345.6789);
    lineNoise = lineNoise * 0.7 + lineNoise2 * 0.3;
    
    // Add an inner mask so lines only appear on the edges
    float innerMask = smoothstep(0.2, 0.8, dist);
    
    // Create the sharp lines by thresholding the noise
    // We animate the threshold based on time to make lines flicker/streak
    float streak = fract(sin(angle * 123.0) * 123.0 + time * 20.0);
    float lineThreshold = 0.8 + 0.1 * streak;
    
    float lineIntensity = step(lineThreshold, lineNoise);
    
    // Smooth the lines slightly
    float smoothLine = smoothstep(lineThreshold - 0.05, lineThreshold, lineNoise);
    
    // Multiply by the radial mask and strength
    float finalIntensity = smoothLine * innerMask * strength;
    
    // Add a pulsing effect to the overall strength
    finalIntensity *= 0.8 + 0.2 * sin(time * 15.0);
    
    // Mix the color
    return mix(color, speedColor.rgb, finalIntensity * speedColor.a);
}
