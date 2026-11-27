// --- 4D Hypercomplex Julia SDF (Audio Reactive) ---
vec4 qSqr(vec4 q) {
    return vec4(q.x*q.x - dot(q.yzw, q.yzw), 2.0*q.x*q.yzw);
}

float mapEpiMorph(vec3 p, out vec3 glow) {
    vec4 z = vec4(p, 0.0);
    float t = pc.time * 0.25;
    // The 4D Latent Coordinate 'c' is driven by time and audio spectrum
    vec4 c = vec4(
        sin(t) * 0.45,
        cos(t * 0.8) * 0.5 + pc.audioSpectrum.x * 0.3, // Bass pushes Y latent
        sin(t * 0.5) * 0.4,
        cos(t * 1.2) * 0.3 - pc.audioSpectrum.y * 0.15 // Mid pushes W latent
    );
    float md2 = 1.0;
    float mz2 = dot(z, z);
    vec4 trap = vec4(1e20);
    
    for(int i=0; i<8; i++) {
        md2 *= 4.0 * mz2;
        z = qSqr(z) + c;
        trap = min(trap, abs(z));
        mz2 = dot(z, z);
        if(mz2 > 4.0) break;
    }
    glow = mix(vec3(0.0, 0.8, 1.0), vec3(1.0, 0.1, 0.5), clamp(trap.y * 2.0, 0.0, 1.0));
    glow += vec3(0.5, 0.1, 1.0) * pc.audioSpectrum.z * trap.z * 2.0;
    return 0.25 * sqrt(mz2/max(md2, 1e-4)) * log(mz2);
}
