// shaders/lib/postfx_lensdroplets.glsl
// Phase 20.0: Screen Space Lens Droplets (Raindrops on Camera Lens)

float hash12_droplet(vec2 p) {
    vec3 p3  = fract(vec3(p.xyx) * .1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

vec2 applyLensDropletsDistortion(vec2 uv) {
    if (settings.lensDropletsStrength <= 0.0) return uv;
    
    float rain = view.weatherParams.y;
    if (rain <= 0.0) return uv;
    
    float t = settings.time * 0.8;
    
    vec2 offset = vec2(0.0);
    
    for (int i = 0; i < 3; i++) {
        vec2 grid = uv * (15.0 + float(i)*8.0);
        grid.x += t * 0.1; // wind slant
        grid.y += t * (1.0 + float(i)*0.3); // gravity
        
        vec2 cell = floor(grid);
        vec2 pos = fract(grid) - 0.5;
        
        float n = hash12_droplet(cell + float(i)*10.0);
        if (n < 0.5) continue; // Only half the cells have drops
        
        vec2 dropCenter = (vec2(hash12_droplet(cell), hash12_droplet(cell+100.0)) - 0.5) * 0.5;
        vec2 delta = pos - dropCenter;
        float d = length(delta);
        
        float r = 0.2 + n * 0.15; // Radius
        float mask = smoothstep(r, r * 0.6, d);
        
        if (mask > 0.0) {
            // Calculate a bump-like normal
            vec2 normal = delta / r;
            offset += normal * mask * (0.04 * rain * settings.lensDropletsStrength);
        }
    }
    
    return uv - offset;
}
