// --- 8D Octonionic G2 Lie Cathedral (Projected to 3D) ---
// Simulates non-associative folding geometries
float mapOctonionG2(vec3 p, out vec3 glow) {
    vec3 z = p;
    float scale = 1.0;
    float r = dot(z, z);
    
    // Audio driven G2 symmetries
    float fold_speed = pc.time * 0.15;
    vec3 c = vec3(
        0.5 * sin(fold_speed) + pc.audioSpectrum.x * 0.2,
        0.5 * cos(fold_speed * 1.3),
        0.5 * sin(fold_speed * 0.7) - pc.audioSpectrum.y * 0.1
    );

    for (int i = 0; i < 7; i++) {
        // G2 Root system folding (Hexagonal symmetries)
        z.xy = abs(z.xy);
        if (z.x - z.y < 0.0) z.xy = z.yx;
        if (z.x + z.y < 0.0) z.xy = -z.xy;
        
        // Menger/Mandelbox-style spherical fold
        float r2 = dot(z, z);
        if (r2 < 0.25) {
            z *= 4.0;
            scale *= 4.0;
        } else if (r2 < 1.0) {
            z /= r2;
            scale /= r2;
        }
        
        // Non-associative scaling (pseudo-octonion)
        z = 2.0 * z - c;
        scale = scale * 2.0;
        
        r = dot(z, z);
        if (r > 100.0) break;
    }
    
    // G2 Holomorphic Glow
    glow = mix(vec3(1.0, 0.4, 0.1), vec3(0.2, 0.9, 1.0), clamp(length(z) * 0.1, 0.0, 1.0));
    glow += vec3(0.8, 0.2, 0.9) * pc.audioSpectrum.z * 1.5; // High freq excites the G2 vortex
    
    return (length(z) - 1.5) / scale;
}
