// shaders/lib/postfx_nightvision.glsl — Night Vision Goggles post-process effect.
//
// Simulates light amplification, phosphor decay (glow), high-frequency noise,
// and scanlines typical of NVG.
//
// Included in post.frag.

#ifndef MGFX_SHADERS_LIB_POSTFX_NIGHTVISION_GLSL
#define MGFX_SHADERS_LIB_POSTFX_NIGHTVISION_GLSL

// Hash function for noise
float nvgHash(vec2 p) {
    return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453);
}

vec3 applyNightVision(vec3 color, vec2 uv, vec2 screenUv) {
    float strength = settings.nightVisionColorAndStrength.a;
    if (strength <= 0.0) return color;

    // 1. Amplification (Luminance)
    float luminance = dot(color, vec3(0.2126, 0.7152, 0.0722));
    
    // Non-linear amplification to boost darks but not blow out brights as much
    float amplified = log(1.0 + luminance * 10.0) * 1.5;

    // 2. Add high-frequency phosphor noise
    float timeVal = fract(settings.time * 10.0); // fast changing noise
    float noise = nvgHash(screenUv * 150.0 + timeVal);
    // Mix noise heavily into the amplified signal
    float noisySignal = mix(amplified, amplified * noise, 0.3);

    // 3. Scanlines (tube artifacts)
    float scanline = sin(screenUv.y * 800.0) * 0.04;
    noisySignal += scanline;

    // 4. Map to NVG color
    // Use the push constant color (usually green)
    vec3 nvgColor = settings.nightVisionColorAndStrength.rgb;
    
    // Give bright spots a slightly whiter tint (over-saturation)
    vec3 result = mix(nvgColor * noisySignal, vec3(1.0), smoothstep(0.8, 1.5, noisySignal));

    // 5. Mild tube vignette (darken edges to simulate binocular tube)
    vec2 offset = screenUv - 0.5;
    float dist = dot(offset, offset);
    float tubeMask = smoothstep(0.3, 0.15, dist);
    
    result *= tubeMask;

    return mix(color, result, strength);
}

#endif // MGFX_SHADERS_LIB_POSTFX_NIGHTVISION_GLSL
