// shaders/lib/postfx_retrocrt.glsl
// Phase 4.5 — Retro CRT / Glitch Effect
// Included in post.frag

#ifndef MGFX_SHADERS_LIB_POSTFX_RETROCRT_GLSL
#define MGFX_SHADERS_LIB_POSTFX_RETROCRT_GLSL

// Distort UVs to curve the screen like an old CRT monitor
vec2 applyBarrelDistortion(vec2 uv) {
    if (settings.retroCrtStrength <= 0.0) return uv;
    vec2 cc = uv - 0.5;
    float dist = dot(cc, cc);
    // 0.2 factor controls the bulge intensity
    return uv + cc * (dist + 0.1 * dist * dist) * settings.retroCrtStrength * 0.4;
}

// Apply scanlines, chromatic aberration (RGB split), and screen flicker
vec3 applyRetroCRT(vec3 color, vec2 originalUV, vec2 distortedUV) {
    if (settings.retroCrtStrength <= 0.0) return color;
    
    // Sample with slight chromatic aberration
    float amount = settings.retroCrtStrength * 0.01;
    
    // Since we are in linear space, we sample the already accumulated linear color here.
    // However, since we don't have a separated texture sampler for the current state of color,
    // we simulate RGB split by shifting the incoming color slightly using the texture again.
    // To be perfectly accurate we should do it at the start of post.frag, but we can do a simplified version:
    // We already distorted the UVs for the whole pipeline by modifying vUV at the top of main.
    
    // 1. Scanlines
    // Multiply color by a sine wave based on Y coordinate
    float count = 800.0; // High frequency lines
    float s1 = sin(distortedUV.y * count * 3.14159265);
    float scanline = mix(1.0, 0.75 + 0.25 * s1, settings.retroCrtStrength);
    
    // 2. Flicker / Refresh line
    float t = settings.time * 2.0;
    float refresh = sin(distortedUV.y * 10.0 + t) * cos(distortedUV.y * 25.0 - t * 3.0);
    refresh = smoothstep(0.9, 1.0, refresh) * 0.1 * settings.retroCrtStrength;
    
    // 3. Phosphor trail / bleed
    color = color * scanline + refresh * vec3(1.0, 1.0, 1.0);
    
    // 4. Border darken
    float vignette = smoothstep(0.0, 0.05, distortedUV.x) * smoothstep(1.0, 0.95, distortedUV.x) *
                     smoothstep(0.0, 0.05, distortedUV.y) * smoothstep(1.0, 0.95, distortedUV.y);
                     
    color *= mix(1.0, vignette, settings.retroCrtStrength);
    
    return color;
}

#endif // MGFX_SHADERS_LIB_POSTFX_RETROCRT_GLSL
