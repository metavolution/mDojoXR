// --- 3D Mandelbulb (Degree 8 Dynamic) ---
float mapMandelbulb(vec3 p, out vec3 glow) {
    vec3 z = p;
    float dr = 1.0;
    float r = 0.0;
    
    // Power dynamically shifts based on time and audio spectrum
    float power = 8.0 + 3.0 * sin(pc.time * 0.15) + pc.audioSpectrum.x * 2.0;
    
    vec4 trap = vec4(1e20);

    for (int i = 0; i < 8; i++) {
        r = length(z);
        if (r > 2.0) break;
        
        // convert to polar coordinates
        float theta = acos(z.z / r);
        float phi = atan(z.y, z.x);
        dr = pow(r, power - 1.0) * power * dr + 1.0;
        
        // scale and rotate the point
        float zr = pow(r, power);
        theta = theta * power;
        phi = phi * power;
        
        // convert back to cartesian coordinates
        z = zr * vec3(sin(theta)*cos(phi), sin(phi)*sin(theta), cos(theta));
        
        // Latent offset driven by audio
        vec3 offset = p + vec3(
            pc.audioSpectrum.y * 0.1, 
            0.0, 
            pc.audioSpectrum.z * 0.1
        );
        z += offset;
        
        trap = min(trap, vec4(abs(z), dot(z,z)));
    }
    
    glow = mix(vec3(0.0, 1.0, 0.5), vec3(1.0, 0.2, 0.7), clamp(trap.w * 0.25, 0.0, 1.0));
    glow += vec3(0.9, 0.8, 0.1) * pc.audioSpectrum.y * trap.x * 2.0;
    
    return 0.5 * log(r) * r / max(dr, 1e-4);
}
