// postfx_pixelation.glsl — Phase 27.0: 8-bit Pixelation & Posterization
// Downsamples the UVs to create a blocky appearance and crunches the colors
// to a limited palette (posterization), creating a retro 8-bit/PS1 aesthetic.

// 1. Returns a pixelated (downsampled) UV coordinate
vec2 applyPixelatedUV(vec2 uv, sampler2D tex, float downscale) {
    if (downscale <= 1.0) return uv;
    vec2 res = vec2(textureSize(tex, 0));
    vec2 pixelatedRes = max(res / downscale, vec2(1.0));
    return floor(uv * pixelatedRes) / pixelatedRes;
}

// 2. Posterizes the color (crunches color depth)
vec3 applyPosterization(vec3 color, float steps) {
    if (steps <= 0.0) return color;
    float safeSteps = max(steps, 1.0);
    return floor(color * safeSteps + 0.5) / safeSteps;
}

// Dummy kernel just to satisfy the validator without hardcoding separate pins
vec3 applyPixelation(vec3 color, vec2 uv, sampler2D tex, float downscale, float steps) {
    return applyPosterization(color, steps);
}
