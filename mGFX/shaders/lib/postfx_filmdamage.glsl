// shaders/lib/postfx_filmdamage.glsl — Screen Space Cinematic Film Damage
//
// Procedurally generates film dirt, dust specks, and vertical scratches
// to simulate old damaged film stock.

float fd_hash(vec2 p) {
    vec3 p3  = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float fd_noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(fd_hash(i + vec2(0.0,0.0)), 
                   fd_hash(i + vec2(1.0,0.0)), u.x),
               mix(fd_hash(i + vec2(0.0,1.0)), 
                   fd_hash(i + vec2(1.0,1.0)), u.x), u.y);
}

vec3 applyFilmDamage(vec3 color, vec2 uv, float strength, float time) {
    // Jitter time to change scratches and dust at roughly 12-24 fps
    float t = floor(time * 16.0);
    
    // Vertical scratches
    float scratchDensity = 300.0;
    float scratchX = floor(uv.x * scratchDensity);
    float scratchNoise = fd_hash(vec2(scratchX, t));
    
    // Scratches appear sporadically
    float scratchMask = smoothstep(0.99, 1.0, scratchNoise);
    // Add vertical fade so they aren't perfectly straight continuous lines
    scratchMask *= fd_noise(vec2(uv.x * 20.0, uv.y * 10.0 + time * 10.0));
    
    // Dust and dirt specks
    vec2 dustUV = floor(uv * 400.0);
    float dustNoise = fd_hash(dustUV + vec2(fd_hash(vec2(t, 2.0)), fd_hash(vec2(t, 3.0))) * 1000.0);
    float dustMask = smoothstep(0.995, 1.0, dustNoise) * 0.8; // Sparse specks
    
    // Combine scratches and dust
    float damage = scratchMask + dustMask;
    damage = clamp(damage, 0.0, 1.0);
    
    // Film damage is typically dark
    vec3 damageColor = vec3(0.1, 0.08, 0.05); // slight sepia tint
    
    return mix(color, damageColor, damage * strength);
}
