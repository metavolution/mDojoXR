// Binding-free fog medium math shared by analytical post and froxel injection.
// Callers choose where to sample density and how to scale phase radiance.
#ifndef MGFX_SHADERS_LIB_FOG_MEDIUM_GLSL
#define MGFX_SHADERS_LIB_FOG_MEDIUM_GLSL

// ─── Procedural 3D value-noise ────────────────────────────────────────────
//
// Trig-free, branch-free fractional hash on a 3D world-space
// coordinate — adapted from "Hash without Sine" (David Hoskins). Used to
// modulate fog density so the height-fog envelope reads as actual *volume*
// rather than a smooth analytic gradient.
float fogNoiseHash13(vec3 p) {
    p  = fract(p * vec3(443.8975, 397.2973, 491.1871));
    p += dot(p, p.yzx + 19.19);
    return fract((p.x + p.y) * p.z);
}

// Trilinear value-noise — 8 hash taps + 7 mixes for a smooth low-frequency
// 3D field. The `* 0.5 + 0.5` bias is absorbed into the caller's re-bias
// step; this function returns [0..1]. Frequency is pinned at one cycle per
// ~2 wu (demo asset scale), reading as gentle mist clumping without strobing
// on small camera moves. Authors dial density via `volTint.w` (noiseAmplitude).
float fogNoise(vec3 wp) {
    const float kFreq = 0.5;
    vec3 p = wp * kFreq;
    vec3 i = floor(p);
    vec3 f = p - i;
    // Hermite smoothstep: u = f²(3 − 2f) — C¹ continuous, avoids banding.
    vec3 u = f * f * (3.0 - 2.0 * f);
    float n000 = fogNoiseHash13(i + vec3(0.0, 0.0, 0.0));
    float n100 = fogNoiseHash13(i + vec3(1.0, 0.0, 0.0));
    float n010 = fogNoiseHash13(i + vec3(0.0, 1.0, 0.0));
    float n110 = fogNoiseHash13(i + vec3(1.0, 1.0, 0.0));
    float n001 = fogNoiseHash13(i + vec3(0.0, 0.0, 1.0));
    float n101 = fogNoiseHash13(i + vec3(1.0, 0.0, 1.0));
    float n011 = fogNoiseHash13(i + vec3(0.0, 1.0, 1.0));
    float n111 = fogNoiseHash13(i + vec3(1.0, 1.0, 1.0));
    float nx00 = mix(n000, n100, u.x);
    float nx10 = mix(n010, n110, u.x);
    float nx01 = mix(n001, n101, u.x);
    float nx11 = mix(n011, n111, u.x);
    float nxy0 = mix(nx00, nx10, u.y);
    float nxy1 = mix(nx01, nx11, u.y);
    return mix(nxy0, nxy1, u.z);   // [0..1]
}

// ─── Henyey-Greenstein single-scattering phase function ──────────────────
//
// Canonical analytic Mie approximation: at g=0 isotropic; g>0 forward-
// scatter (sun halo); g<0 back-scatter. Returns a dimensionless phase
// weight without 1/(4π). Analytical fog uses it as an artistic halo weight;
// froxel injection applies 1/(4π) for its per-length scattering model.
// Both use authored `sunColorScatter.w`. g is clamped to [-0.99, 0.99] to keep the
// denominator well-conditioned at the singular poles.
float henyeyGreenstein(float cosTheta, float g) {
    float gC  = clamp(g, -0.99, 0.99);
    float g2  = gC * gC;
    float den = 1.0 + g2 - 2.0 * gC * clamp(cosTheta, -1.0, 1.0);
    return (1.0 - g2) / max(pow(den, 1.5), 1e-6);
}

// Zero amplitude is exact identity and avoids all eight noise/hash taps.
float fogDensityScale(vec3 worldPos, float noiseAmplitude) {
    float amplitude = clamp(noiseAmplitude, 0.0, 1.0);
    if (amplitude <= 0.0) return 1.0;
    return 1.0 + amplitude * (fogNoise(worldPos) * 2.0 - 1.0) * 0.5;
}

#endif // MGFX_SHADERS_LIB_FOG_MEDIUM_GLSL
