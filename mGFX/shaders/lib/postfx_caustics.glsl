// shaders/lib/postfx_caustics.glsl
// Phase 22.0 — Procedural Screen Space Caustics
// Reconstructs world position from depth and applies animated Voronoi noise
// to simulate light refraction through water.

#ifndef MGFX_SHADERS_LIB_POSTFX_CAUSTICS_GLSL
#define MGFX_SHADERS_LIB_POSTFX_CAUSTICS_GLSL

// 2D Hash function
vec2 causticsHash(vec2 p) {
    p = vec2(dot(p, vec2(127.1, 311.7)), dot(p, vec2(269.5, 183.3)));
    return fract(sin(p) * 43758.5453);
}

// Smooth Voronoi
float causticsVoronoi(vec2 x) {
    vec2 n = floor(x);
    vec2 f = fract(x);

    float m = 8.0;
    for (int j = -1; j <= 1; j++) {
        for (int i = -1; i <= 1; i++) {
            vec2 g = vec2(float(i), float(j));
            vec2 o = causticsHash(n + g);
            o = 0.5 + 0.5 * sin(settings.time * settings.causticsSpeed + 6.2831 * o);
            vec2 r = g - f + o;
            float d = dot(r, r);
            m = min(m, d);
        }
    }
    return sqrt(m);
}

vec3 applyCaustics(vec3 linear, vec2 uv, float depth) {
    // Pass-through bypass: this function returns `linear + caustics`, so
    // the disabled/sky early-outs must return the untouched input — a
    // vec3(0.0) here blacks out the whole frame when caustics are off.
    if (settings.causticsStrength <= 0.0) return linear;
    if (depth >= 0.99999) return linear; // Ignore sky

    // Reconstruct world position
    vec3 worldPos = reconstructWorldPos(uv, depth);
    
    // Project world position from top-down (XZ plane)
    vec2 causticsUV = worldPos.xz * settings.causticsScale;
    
    // Generate two layers of Voronoi noise moving in opposite directions
    float v1 = causticsVoronoi(causticsUV + vec2(settings.time * settings.causticsSpeed * 0.5));
    float v2 = causticsVoronoi(causticsUV * 1.5 - vec2(settings.time * settings.causticsSpeed * 0.4));
    
    // Combine and invert for thin bright lines
    float c = v1 * v2;
    c = 1.0 - c;
    c = pow(c, 4.0); // Sharpen lines
    
    // Fade out based on height (Y-axis) and distance to prevent infinite repetition
    float heightFade = smoothstep(5.0, -5.0, worldPos.y); // Fades out above Y=5
    float distFade = 1.0 - smoothstep(10.0, 100.0, length(worldPos.xz - view.eyePosWorld.xz));
    
    float mask = c * heightFade * distFade * settings.causticsStrength;
    
    // Slight bluish tint
    vec3 causticsColor = vec3(0.8, 0.9, 1.0) * mask;
    
    // Add to linear color
    return linear + causticsColor;
}

#endif // MGFX_SHADERS_LIB_POSTFX_CAUSTICS_GLSL
