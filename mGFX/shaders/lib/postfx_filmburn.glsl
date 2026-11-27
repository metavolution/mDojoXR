// shaders/lib/postfx_filmburn.glsl
// Phase 54.0 — Screen Space Cinematic Film Burn Effect

// 2D Random
float fb_random(in vec2 st) {
    return fract(sin(dot(st.xy, vec2(12.9898,78.233))) * 43758.5453123);
}

// 2D Noise
float fb_noise(in vec2 st) {
    vec2 i = floor(st);
    vec2 f = fract(st);

    float a = fb_random(i);
    float b = fb_random(i + vec2(1.0, 0.0));
    float c = fb_random(i + vec2(0.0, 1.0));
    float d = fb_random(i + vec2(1.0, 1.0));

    vec2 u = f*f*(3.0-2.0*f);

    return mix(a, b, u.x) +
            (c - a)* u.y * (1.0 - u.x) +
            (d - b) * u.x * u.y;
}

// FBM
float fb_fbm(in vec2 st) {
    float v = 0.0;
    float a = 0.5;
    vec2 shift = vec2(100.0);
    mat2 rot = mat2(cos(0.5), sin(0.5), -sin(0.5), cos(0.50));
    for (int i = 0; i < 5; ++i) {
        v += a * fb_noise(st);
        st = rot * st * 2.0 + shift;
        a *= 0.5;
    }
    return v;
}

vec3 applyFilmBurn(vec3 color, vec2 uv, float strength, float speed, float time) {
    if (strength <= 0.0) return color;

    float t = time * speed;
    
    // Dynamic edge leaks driven by sine waves and noise
    float leak1 = sin(uv.y * 5.0 + t * 1.5) * 0.5 + 0.5;
    leak1 *= smoothstep(0.4, 0.0, uv.x + sin(t*1.3)*0.15);
    
    float leak2 = cos(uv.y * 3.0 - t * 1.2) * 0.5 + 0.5;
    leak2 *= smoothstep(0.6, 1.0, uv.x + cos(t*0.9)*0.15);
    
    float leak3 = smoothstep(0.7, 1.0, fb_noise(uv * 2.0 + t*2.0)) * smoothstep(0.3, 0.0, uv.y);
    float leak4 = smoothstep(0.7, 1.0, fb_noise(uv * 3.0 - t*1.6)) * smoothstep(0.7, 1.0, uv.y);

    float totalLeak = leak1 + leak2 + leak3 + leak4;
    
    // Apply FBM texture to the leak so it feels like fiery film burning
    float n = fb_fbm(uv * 6.0 + t * 0.5);
    totalLeak *= (n * 0.6 + 0.4);
    
    // Map leak intensity to fiery colors: deep red -> orange -> yellow -> white washout
    vec3 leakColor = vec3(1.0, 0.1, 0.0); // Red
    leakColor = mix(leakColor, vec3(1.0, 0.4, 0.0), smoothstep(0.2, 0.5, totalLeak)); // Orange
    leakColor = mix(leakColor, vec3(1.0, 0.9, 0.1), smoothstep(0.5, 0.8, totalLeak)); // Yellow
    leakColor = mix(leakColor, vec3(1.0, 1.0, 1.0), smoothstep(0.8, 1.2, totalLeak)); // White
    
    float intensity = clamp(totalLeak * strength, 0.0, 1.0);
    
    // Additive blend over the linear image
    return color + leakColor * intensity * 2.0;
}
