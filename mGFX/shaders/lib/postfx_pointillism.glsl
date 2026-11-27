// shaders/lib/postfx_pointillism.glsl — Phase 48.0: Screen Space Pointillism Stylization
#ifndef MGFX_SHADERS_LIB_POSTFX_POINTILLISM_GLSL
#define MGFX_SHADERS_LIB_POSTFX_POINTILLISM_GLSL

#include "postfx_common.glsl"

vec3 applyPointillism(vec3 color, vec2 uv, float strength, float scale, float jitter) {
    if (strength <= 0.001) return color;

    // Simple procedural noise for jittering
    float noise1 = fract(sin(dot(uv, vec2(12.9898, 78.233))) * 43758.5453);
    float noise2 = fract(sin(dot(uv, vec2(39.346, 11.135))) * 43758.5453);
    vec2 randomJitter = vec2(noise1, noise2) - 0.5;

    // Scale UVs for dot pattern
    vec2 scaledUV = uv * scale;
    
    // Create a hexagonal grid pattern approximation
    vec2 grid1 = fract(scaledUV);
    vec2 grid2 = fract(scaledUV + vec2(0.5));
    
    float dist1 = length(grid1 - 0.5);
    float dist2 = length(grid2 - 0.5);
    
    // Pick the closest center
    vec2 cellCenter;
    if (dist1 < dist2) {
        cellCenter = floor(scaledUV) + 0.5;
    } else {
        cellCenter = floor(scaledUV + vec2(0.5));
    }
    
    // Map back to original UV space with jitter
    vec2 sampleUV = cellCenter / scale + randomJitter * jitter / scale;
    
    // Sample the HDR color at the cell center
    vec3 pointColor = texture(hdrColor, sampleUV).rgb;
    
    // Create a dot mask (circle)
    float min_dist = min(dist1, dist2);
    // Smoothstep for anti-aliased dot edges
    float dotMask = 1.0 - smoothstep(0.35, 0.5, min_dist);
    
    // Blend the pointillism effect with the original color based on strength
    // Add a slight darkening between dots to simulate canvas
    vec3 finalColor = mix(vec3(0.05), pointColor, dotMask);
    
    return mix(color, finalColor, strength);
}

#endif // MGFX_SHADERS_LIB_POSTFX_POINTILLISM_GLSL
