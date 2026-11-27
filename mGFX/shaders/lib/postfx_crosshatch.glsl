// shaders/lib/postfx_crosshatch.glsl
// Phase 32.0 — Screen Space Crosshatch Effect
//
// Simulates pen/pencil sketching by using multiple intersecting hatching lines 
// whose density depends on the underlying scene luminance.

vec3 applyCrosshatch(vec3 linearColor, vec2 uv, float spacing) {
    // Determine luminance using Rec. 709 weights
    float luminance = dot(linearColor, vec3(0.2126, 0.7152, 0.0722));
    
    // Scale UV by some spacing to determine grid lines
    // We assume an average aspect ratio for the scale, or we can just use gl_FragCoord directly
    // but uv works well if we assume roughly square or just uniform screen-space grid.
    // To make it resolution independent, we ideally use gl_FragCoord, but passing it is cumbersome,
    // so we just scale UV up by a large number based on spacing. 
    // Spacing here acts inversely (higher spacing = tighter lines) so we multiply.
    
    vec2 pos = gl_FragCoord.xy / spacing;
    
    // Four layers of hatching based on luminance thresholds
    // Bright areas -> 0 lines
    // Mid-bright -> 1 line (\)
    // Mid-dark -> 2 lines (\ and /)
    // Dark -> 3 lines (\, /, and -)
    // Very dark -> 4 lines (\, /, -, and |)
    
    float hatch = 1.0;
    
    if (luminance < 0.7) {
        if (mod(pos.x + pos.y, 10.0) == 0.0) hatch = 0.0;
    }
    if (luminance < 0.5) {
        if (mod(pos.x - pos.y, 10.0) == 0.0) hatch = 0.0;
    }
    if (luminance < 0.3) {
        if (mod(pos.x + pos.y - 5.0, 10.0) == 0.0) hatch = 0.0;
    }
    if (luminance < 0.15) {
        if (mod(pos.x - pos.y - 5.0, 10.0) == 0.0) hatch = 0.0;
    }

    // Mix the hatch color (black) with the original color
    // We can either return pure black/white, or tint the original color.
    // Here we tint the original color.
    return linearColor * hatch;
}
