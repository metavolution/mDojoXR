// shaders/lib/postfx_halation.glsl — Cinematic Film Halation (Phase 17.0)
// Simulates light scattering in the red emulsion layer of analog film.

vec3 applyHalation(vec3 linearColor, vec2 uv) {
    if (settings.halationStrength <= 0.0) return linearColor;

    vec3 halation = vec3(0.0);
    
    // Fast 9-tap gaussian blur on the HDR buffer
    const vec2 offsets[9] = vec2[](
        vec2(-1.0, -1.0), vec2(0.0, -1.0), vec2(1.0, -1.0),
        vec2(-1.0,  0.0), vec2(0.0,  0.0), vec2(1.0,  0.0),
        vec2(-1.0,  1.0), vec2(0.0,  1.0), vec2(1.0,  1.0)
    );
    const float weights[9] = float[](
        0.0625, 0.125, 0.0625,
        0.125,  0.25,  0.125,
        0.0625, 0.125, 0.0625
    );
    
    vec2 texSize = vec2(textureSize(hdrColor, 0));
    vec2 texelSize = (1.0 / texSize) * settings.halationRadius; 

    for (int i = 0; i < 9; i++) {
        vec3 tap = texture(hdrColor, uv + offsets[i] * texelSize).rgb;
        // Extract bright areas
        float luma = dot(tap, vec3(0.2126, 0.7152, 0.0722));
        float factor = max(0.0, luma - settings.halationThreshold);
        halation += tap * factor * weights[i];
    }
    
    // Film halation is predominantly red/orange scattering
    vec3 halationTint = vec3(1.0, 0.15, 0.02); 
    
    // Apply halation additively
    return linearColor + (halation * halationTint * settings.halationStrength);
}
