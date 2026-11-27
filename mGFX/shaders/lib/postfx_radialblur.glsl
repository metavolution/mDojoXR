// shaders/lib/postfx_radialblur.glsl — Screen Space Radial Blur (Action/Speed Blur)
// Phase 30.0

// Approximates radial action blur by sampling the HDR input along a line toward the screen center.
vec3 applyRadialBlur(vec2 uv, float strength, int steps) {
    vec2 center = vec2(0.5, 0.5);
    vec2 dir = center - uv;
    float dist = length(dir);
    
    // Normalize direction
    dir = normalize(dir);
    
    vec3 result = vec3(0.0);
    float totalWeight = 0.0;
    
    // Blur step size based on strength and distance from center
    // The further from center, the stronger the blur
    float blurAmount = strength * dist * 0.05;
    
    for (int i = 0; i < steps; i++) {
        // Calculate offset
        float percent = float(i) / float(steps - 1);
        vec2 sampleUV = uv + dir * (percent * blurAmount);
        
        // Sample HDR color
        vec3 sampleColor = texture(hdrColor, sampleUV).rgb;
        
        // Optionally sample bloom and add it
        vec3 bloomSample = texture(bloomColor, sampleUV).rgb * pc.bloomStrength;
        
        // Weight can decay slightly or just be uniform
        float weight = 1.0;
        
        result += (sampleColor + bloomSample) * weight;
        totalWeight += weight;
    }
    
    return result / totalWeight;
}
