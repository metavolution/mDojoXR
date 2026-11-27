// shaders/lib/postfx_glitch.glsl
// Phase 24.0 — Digital Glitch Effect
// Included in post.frag

#ifndef MGFX_SHADERS_LIB_POSTFX_GLITCH_GLSL
#define MGFX_SHADERS_LIB_POSTFX_GLITCH_GLSL

// Returns a pseudo-random value [0, 1] based on 2D coordinates
float glitchRandom(vec2 co) {
    return fract(sin(dot(co.xy ,vec2(12.9898,78.233))) * 43758.5453);
}

// Applies Digital Glitch / Data Corruption effect
vec3 applyDigitalGlitch(vec3 color, vec2 uv, float strength) {
    if (strength <= 0.0) return color;

    float t = settings.time * 2.0;
    
    // Create a blocky distortion field
    float blockyNoise = glitchRandom(floor(uv * vec2(24.0, 36.0)) + floor(t * 10.0));
    
    // Glitch tearing band
    float tearLine = step(0.95, glitchRandom(vec2(t * 0.5, floor(uv.y * 12.0))));
    float offset = tearLine * (blockyNoise - 0.5) * 0.1 * strength;

    vec2 distortedUV = uv + vec2(offset, 0.0);
    
    // Chromatic Split specifically for glitch bands
    float splitAmount = tearLine * 0.05 * strength * blockyNoise;
    
    // We already passed the base color, but for true chromatic aberration we need to re-sample 
    // from hdrColor if we're moving UVs significantly. Since we're in post.frag,
    // we can access hdrColor, but we should also mix with the input color if not glitching.
    
    vec3 glitchColor = color;
    if (abs(offset) > 0.0 || splitAmount > 0.0) {
        // Red channel shifted right
        glitchColor.r = texture(hdrColor, clamp(distortedUV + vec2(splitAmount, 0.0), 0.0, 1.0)).r;
        // Green channel unshifted
        glitchColor.g = texture(hdrColor, clamp(distortedUV, 0.0, 1.0)).g;
        // Blue channel shifted left
        glitchColor.b = texture(hdrColor, clamp(distortedUV - vec2(splitAmount, 0.0), 0.0, 1.0)).b;
        
        // Ensure exposure and tonemapping isn't entirely lost for the glitch colors by applying rough exposure
        // We know it goes through tonemapping later so we just leave it in HDR space
        // Wait, the input 'color' is already accumulated post effects up to this point. 
        // Re-sampling hdrColor will lose intermediate postfx like SSR.
        // It's better to just use the glitchColor as an overlay or accept the loss of intermediate fx for glitched pixels.
        // Actually, we're in the middle of a linear accumulation chain, so we return the glitched color.
    }
    
    // Noise band (horizontal static)
    float staticNoise = glitchRandom(uv + vec2(t, t)) * strength * 0.15;
    float staticBand = step(0.9, glitchRandom(vec2(floor(uv.y * 4.0), t))) * staticNoise;
    
    glitchColor += vec3(staticBand);
    
    // Apply occasional color inversion block
    if (blockyNoise > 0.98 && strength > 0.5) {
        glitchColor = vec3(1.0) - glitchColor;
    }

    return mix(color, glitchColor, strength);
}

#endif // MGFX_SHADERS_LIB_POSTFX_GLITCH_GLSL
