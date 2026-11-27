// Phase 45.0 — Screen Space Tilt-Shift Effect (Miniature Faking)
#ifndef MGFX_POSTFX_TILTSHIFT_GLSL
#define MGFX_POSTFX_TILTSHIFT_GLSL

// Applies a tilt-shift effect by blurring the image based on the distance from a horizontal focus line.
// Requires a sampler to perform the blur. We use a 7-tap vertical and horizontal gaussian approximation.
// Since post.frag is a single pass, we can do a simplified radial/box blur or sample the bloom chain.
// For a high-quality single-pass blur, we'll do a small multi-tap blur in a loop.
vec3 applyTiltShift(sampler2D hdrSampler, vec2 uv, vec2 texelSize, float strength, float focusLine, float focusWidth) {
    if (strength <= 0.0) {
        return texture(hdrSampler, uv).rgb;
    }

    // Calculate blur amount based on vertical distance from the focus line
    // distance is 0 at the focus line, increasing towards top and bottom
    float dist = abs(uv.y - focusLine);
    
    // Smoothstep creates a clear focus band (width) and a smooth transition into blur
    float blurAmount = smoothstep(focusWidth * 0.5, focusWidth * 1.5, dist) * strength;
    
    if (blurAmount <= 0.01) {
        return texture(hdrSampler, uv).rgb; // Fast path for in-focus area
    }

    // Simple 9-tap box blur scaled by blurAmount
    vec3 result = vec3(0.0);
    float totalWeight = 0.0;
    
    // Scale max radius (e.g. up to 8 texels)
    vec2 radius = texelSize * blurAmount * 8.0;

    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 offset = vec2(float(x), float(y)) * radius;
            result += texture(hdrSampler, uv + offset).rgb;
            totalWeight += 1.0;
        }
    }
    
    return result / totalWeight;
}

#endif // MGFX_POSTFX_TILTSHIFT_GLSL
