// shaders/lib/postfx_vhs.glsl
// Phase 25.0 — VHS / Analog Video Distortion
// Included in post.frag

#ifndef MGFX_SHADERS_LIB_POSTFX_VHS_GLSL
#define MGFX_SHADERS_LIB_POSTFX_VHS_GLSL

// Hash for analog noise
float vhsRandom(vec2 co) {
    return fract(sin(dot(co.xy ,vec2(12.9898,78.233))) * 43758.5453);
}

// 1D noise for tracking lines
float vhsNoise1D(float x) {
    return fract(sin(x * 12.9898) * 43758.5453);
}

vec3 applyVHSDistortion(vec3 color, vec2 uv, float strength) {
    if (strength <= 0.0) return color;

    float t = settings.time;
    
    // 1. Tape Tracking / Waviness
    // Low-frequency sine wave + high-frequency noise for horizontal tearing
    float trackingWobble = sin(uv.y * 10.0 + t * 5.0) * 0.001;
    trackingWobble += (vhsNoise1D(uv.y * 50.0 + t) - 0.5) * 0.003;
    vec2 distortedUV = uv;
    distortedUV.x += trackingWobble * strength;

    // 2. VCR Tracking Lines (horizontal rolling bands)
    float trackingLine = step(0.9, sin(uv.y * 20.0 - t * 8.0) * 0.5 + 0.5);
    float trackingNoise = vhsRandom(uv * vec2(1.0, 50.0) + vec2(t)) * 0.1;
    distortedUV.x += trackingLine * trackingNoise * strength;

    // 3. Chromatic Separation / Color Bleed (YIQ shift approximation)
    // Analog video has lower chroma resolution than luma, causing horizontal color bleed
    float colorBleedAmount = 0.003 * strength;
    
    // Re-sample using distorted UVs for chromatic shift
    // Note: Like glitch, we resample hdrColor to avoid losing the accumulated linear color, 
    // but practically we should just use distortedUV for offseting current color 
    // to preserve intermediate passes. Since we don't have a buffer of the intermediate,
    // we use a screen-space trick: we just add/mix the original linear color
    
    vec3 vhsColor = color;
    if (strength > 0.0) {
        // Red shifted slightly right
        vhsColor.r = texture(hdrColor, clamp(distortedUV + vec2(colorBleedAmount, 0.0), 0.0, 1.0)).r;
        // Green centered
        vhsColor.g = texture(hdrColor, clamp(distortedUV, 0.0, 1.0)).g;
        // Blue shifted left
        vhsColor.b = texture(hdrColor, clamp(distortedUV - vec2(colorBleedAmount, 0.0), 0.0, 1.0)).b;
    }

    // 4. Luma Noise (grain)
    float lumaNoise = (vhsRandom(uv + vec2(t, -t)) - 0.5) * 0.1 * strength;
    vhsColor += vec3(lumaNoise);

    // 5. Tape Crease / Tracking artifacts (bright horizontal flashes)
    float crease = step(0.99, vhsNoise1D(uv.y * 2.0 - t * 4.0)) * 0.2 * strength;
    vhsColor += vec3(crease);

    return mix(color, vhsColor, strength);
}

#endif // MGFX_SHADERS_LIB_POSTFX_VHS_GLSL
