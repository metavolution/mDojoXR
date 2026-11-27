// shaders/lib/postfx_synthwave.glsl
// Phase 42.0 — Screen Space Synthwave / Outrun Grid Stylization Effect
// Adds a retro-futuristic grid to the lower half of the screen and applies an Outrun-style
// color grading to the scene.

vec3 applySynthwave(vec3 color, vec2 uv, float strength, float time) {
    if (strength <= 0.0) return color;
    
    // Synthwave color palette (neon pink, cyan, purple)
    vec3 outrunSkyTop = vec3(0.05, 0.0, 0.2); // Dark purple
    vec3 outrunSkyBot = vec3(0.8, 0.1, 0.5);  // Neon pink
    
    vec3 outrunGridCol = vec3(0.0, 1.0, 0.8); // Cyan
    
    vec3 result = color;
    
    // 1. Synthwave Color Grading
    // Desaturate slightly, boost contrast, shift colors towards purple/pink/cyan
    float lum = dot(result, vec3(0.299, 0.587, 0.114));
    vec3 tint = mix(vec3(0.1, 0.6, 1.0), vec3(1.0, 0.0, 0.6), lum);
    result = mix(result, result * tint * 2.0, strength * 0.5);

    // 2. Horizon Sun (Optional, stylized sun near center horizon)
    vec2 sunPos = vec2(0.5, 0.55);
    float sunDist = length(uv - sunPos);
    if (sunDist < 0.15 && uv.y < 0.55) {
        // Create sliced sun effect
        float slice = fract((uv.y - sunPos.y) * 40.0 - time * 2.0);
        if (slice < 0.6 || uv.y > 0.53) {
            vec3 sunColor = mix(vec3(1.0, 0.9, 0.0), vec3(1.0, 0.0, 0.4), (uv.y - (sunPos.y - 0.15)) / 0.3);
            result = mix(result, sunColor * 2.0, strength * smoothstep(0.15, 0.14, sunDist));
        }
    }

    // 3. Perspective Grid (Ground plane)
    if (uv.y > 0.55) { // Below horizon
        // Perspective projection
        vec2 gridUV;
        gridUV.x = (uv.x - 0.5) / (uv.y - 0.5) * 0.5;
        gridUV.y = 1.0 / (uv.y - 0.5) * 0.5;
        
        // Move grid towards camera
        gridUV.y -= time * 2.0;
        
        // Grid lines
        vec2 grid = fract(gridUV * 10.0);
        vec2 fw = fwidth(gridUV * 10.0);
        vec2 lines = smoothstep(1.0 - fw, 1.0 - fw * 0.5, grid) + smoothstep(fw, fw * 0.5, grid);
        
        float line = max(lines.x, lines.y);
        
        // Distance fade
        float fade = smoothstep(0.55, 0.8, uv.y);
        
        // Combine grid
        result = mix(result, outrunGridCol * 3.0, line * fade * strength);
    }
    
    // 4. Scanlines
    float scanline = sin(uv.y * 800.0) * 0.04 * strength;
    result -= scanline;
    
    return mix(color, result, strength);
}
