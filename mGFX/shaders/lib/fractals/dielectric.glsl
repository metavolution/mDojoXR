// --- Dielectric Manifold Non-linear Volumetric Attractor ---
// Inspired by:
//   f z,d
//   @(40) {
//     f3 p = z * nor(2*C.rgb - R.xyy), t=p
//     d=3; @(6) d+=d,
//     p += sin(p.zxy*d+z-T) / d
//     z += abs(1-len(p.xy))/3;
//     O += .002*(1+cos(9/z-T))/abs(f4(t.xy,-t)-1)
//   }
//   O = tanh(O+.1*len(O));

#ifndef DIELECTRIC_FRACTAL_GLSL
#define DIELECTRIC_FRACTAL_GLSL

float mapDielectric(vec3 p, out vec3 glow) {
    vec3 q = p;
    float T = pc.time * 0.5;
    float z = 0.05;
    vec4 O = vec4(0.0);
    float d = 3.0;
    
    // 6-step multi-scale trigonometric folding
    for (int k = 0; k < 6; ++k) {
        d += d;
        q += sin(q.zxy * d + z - T) / d;
    }
    
    // Core distance approximation based on deformed cylindrical and spherical metric
    float radial = length(q.xy);
    float dCore = abs(1.0 - radial) * 0.3333;
    
    // Attractor resonance field with 4-pole dielectric boundary singularity
    vec4 denom = max(abs(vec4(p.xy, -p.xy) - 1.0), vec4(0.005));
    float pulse = 1.0 + cos(9.0 / max(dCore, 0.02) - T);
    O = (0.002 * pulse) / denom;
    
    vec4 sat = O + 0.1 * length(O);
    O = tanh(sat);
    
    // Map 4-pole dielectric polarizations (+X, +Y, -X, -Y) into chromatic RGB
    vec3 col = O.x * vec3(1.0, 0.30, 0.08)
             + O.y * vec3(0.08, 1.0, 0.45)
             + O.z * vec3(0.12, 0.50, 1.0)
             + O.w * vec3(0.95, 0.15, 0.85);
    glow = mix(O.rgb + vec3(O.w * 0.5, 0.0, O.w * 0.7), col, 0.65);
    
    return max(dCore, 0.001);
}

#endif // DIELECTRIC_FRACTAL_GLSL
