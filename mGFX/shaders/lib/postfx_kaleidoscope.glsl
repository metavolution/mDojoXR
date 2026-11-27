// shaders/lib/postfx_kaleidoscope.glsl — Screen Space Kaleidoscope / Prism Effect
// Phase 31.0

// Implements a symmetric fractal-like mirroring around the screen center.
vec2 applyKaleidoscope(vec2 uv, float strength, float segments) {
    if (strength <= 0.0) return uv;
    
    vec2 center = vec2(0.5, 0.5);
    vec2 uvCentered = uv - center;
    
    // Correct for aspect ratio to keep the kaleidoscope circular.
    // Assuming 16:9 for approximation, but ideally we'd pass inverse screen size.
    // For now, working in normalized UV space creates a slightly squashed kaleidoscope
    // which is perfectly fine for postfx aesthetics.
    
    float radius = length(uvCentered);
    float angle = atan(uvCentered.y, uvCentered.x);
    
    float tau = 6.28318530718;
    float segmentAngle = tau / max(segments, 1.0);
    
    // Wrap the angle into a single segment
    angle = mod(angle, segmentAngle);
    
    // Mirror every other segment so they connect seamlessly
    angle = abs(angle - segmentAngle / 2.0);
    
    // Reconstruct the UV
    vec2 kalUV = vec2(cos(angle), sin(angle)) * radius;
    
    // Blend between original UV and kaleidoscope UV based on strength
    return mix(uv, kalUV + center, strength);
}
