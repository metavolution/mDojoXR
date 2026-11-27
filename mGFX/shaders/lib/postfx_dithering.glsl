// lib/postfx_dithering.glsl
// Phase 40.0 — Screen Space Dithering Stylization Effect (1-bit / Bayer Matrix)

const int bayerMatrix8x8[64] = int[](
    0, 32,  8, 40,  2, 34, 10, 42,
   48, 16, 56, 24, 50, 18, 58, 26,
   12, 44,  4, 36, 14, 46,  6, 38,
   60, 28, 52, 20, 62, 30, 54, 22,
    3, 35, 11, 43,  1, 33,  9, 41,
   51, 19, 59, 27, 49, 17, 57, 25,
   15, 47,  7, 39, 13, 45,  5, 37,
   63, 31, 55, 23, 61, 29, 53, 21
);

vec3 applyDithering(vec3 color, vec2 fragCoord, float strength, float scale) {
    if (strength <= 0.0) return color;

    // Scale pixel coordinates for chunkier dithering
    vec2 scaledCoord = fragCoord / max(scale, 1.0);
    
    int x = int(mod(scaledCoord.x, 8.0));
    int y = int(mod(scaledCoord.y, 8.0));
    float limit = float(bayerMatrix8x8[x + y * 8]) / 64.0;
    
    // Perceptual luminance
    float luminance = dot(color, vec3(0.2126, 0.7152, 0.0722));
    
    // Dither step
    float ditheredLuma = step(limit, luminance);
    
    vec3 ditheredColor = vec3(ditheredLuma);

    return mix(color, ditheredColor, strength);
}
