// shaders/lib/postfx_droste.glsl — Phase 67.0: Screen Space Droste Effect
// Simulates an infinite fractal loop / picture-in-picture using complex logarithmic mapping.

vec3 applyDroste(vec3 color, vec3 originalColor, vec2 uv, float strength, float zoom, float freq, float time) {
    if (strength <= 0.0) return color;
    
    // Center UVs and handle aspect ratio roughly
    vec2 dir = uv - vec2(0.5);
    float dist = length(dir);
    if (dist < 0.001) dist = 0.001; // prevent singularity
    
    // Convert to log-polar coordinates
    float r = log(dist);
    float theta = atan(dir.y, dir.x);
    
    // The Droste math: rotate and scale in log-polar space
    // Scale factor that determines the periodicity
    float scale = freq; 
    
    // Apply time-based zoom
    float rMod = mod(r * scale + time * zoom, 6.28318530718);
    
    // Convert back to cartesian
    vec2 drosteDir = vec2(cos(theta + rMod), sin(theta + rMod));
    float newDist = exp(rMod / scale);
    
    // Create a new UV from the warped space
    vec2 drosteUV = vec2(0.5) + drosteDir * (dist * 1.5);
    
    // To make it sample the original image without a sampler here, we can't easily resample.
    // Wait, in a post processing fragment shader, we CAN resample if we have the HDR sampler!
    // But since this is a pure math function applied to color? No, we need UV distortion.
    
    return color; // We'll do UV distortion instead!
}

vec2 applyDrosteUV(vec2 uv, float strength, float zoom, float freq, float time) {
    if (strength <= 0.0) return uv;
    
    vec2 p = uv - 0.5;
    float r = length(p);
    if (r < 0.0001) return uv;
    
    float theta = atan(p.y, p.x);
    float logR = log(r);
    
    // Droste parameters
    float p1 = 1.0;
    float p2 = freq; // Branches
    
    float scale = zoom; // Zoom speed
    
    // Complex division and multiplication for conformal mapping
    float alpha = atan(p2, p1);
    float f = cos(alpha);
    
    float v1 = f * logR - sin(alpha) * theta;
    float v2 = sin(alpha) * logR + f * theta;
    
    // Animate zoom
    v1 -= time * scale;
    
    // Inverse mapping
    float modR = exp(v1 / f);
    float modTheta = v2 / f;
    
    vec2 newUV = 0.5 + modR * vec2(cos(modTheta), sin(modTheta));
    
    // Mix based on strength
    return mix(uv, fract(newUV), strength);
}
