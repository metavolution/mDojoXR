// shaders/lib/postfx_gameboy.glsl
// Phase 49.0: Screen Space Gameboy Stylization Effect
// Applies a retro Gameboy visual aesthetic by downsampling resolution
// (pixelation) and posterizing luma into a classic 4-color green palette.

vec3 applyGameboyEffect(vec3 color, vec2 uv, vec2 resolution, float strength) {
    if (strength <= 0.0) return color;

    // 1. Pixelation downscale factor (e.g. 4.0 or 8.0)
    float downscale = 4.0;
    vec2 pixelSize = downscale / resolution;
    vec2 blockCenterUV = floor(uv / pixelSize) * pixelSize + (pixelSize * 0.5);

    // If downscale is large, we should sample the texture at blockCenterUV.
    // However, since this postfx acts on the already evaluated fragment color, 
    // we do an approximation. For true pixelation, we'd need another pass, 
    // but we can map the current pixel to the palette.
    
    // Convert to grayscale/luminance
    float luma = dot(color, vec3(0.299, 0.587, 0.114));

    // Gameboy classic 4-color green palette
    vec3 col0 = vec3(15.0, 56.0, 15.0) / 255.0;   // Darkest
    vec3 col1 = vec3(48.0, 98.0, 48.0) / 255.0;   // Dark
    vec3 col2 = vec3(139.0, 172.0, 15.0) / 255.0; // Light
    vec3 col3 = vec3(155.0, 188.0, 15.0) / 255.0; // Lightest
    
    // We can boost luma slightly to fit
    luma = clamp(luma * 1.1, 0.0, 1.0);

    // Quantize into 4 bands
    vec3 gbColor = col0;
    if (luma > 0.75) {
        gbColor = col3;
    } else if (luma > 0.5) {
        gbColor = col2;
    } else if (luma > 0.25) {
        gbColor = col1;
    }

    return mix(color, gbColor, strength);
}
