#ifndef MGFX_PARTICLE_FLUID_FIELD_GLSL
#define MGFX_PARTICLE_FLUID_FIELD_GLSL

// Moment components use 64 subunits per fixed-point mass unit. At the
// descriptor limit (4096 particles, scale 4096), |moment| <= 2^30.
const float kParticleMomentScale = 64.0;
const float kParticleMinWeight = 0.05;
const float kParticleSurfaceIsoLevel = 0.0;

float particle_centroid_field(ivec4 moment, float fixedScale,
                              float supportRadius, float surfaceRadius) {
    if (supportRadius <= 0.0 || isnan(supportRadius) || isinf(supportRadius)) return -1e-6;
    if (moment.x <= 0 || fixedScale <= 0.0 || surfaceRadius <= 0.0 ||
        isnan(surfaceRadius) || isinf(surfaceRadius)) return -supportRadius;
    const float mass = float(moment.x);
    const vec3 meanOffset = vec3(moment.yzw) * (supportRadius / (mass * kParticleMomentScale));
    const float weight = mass / fixedScale;
    // The weight guard closes the support footprint smoothly before tiny
    // quantized tails can generate artificial far-field surfaces.
    const float field = min(surfaceRadius - length(meanOffset),
                            supportRadius * (weight / kParticleMinWeight - 1.0));
    return isnan(field) || isinf(field) ? -supportRadius : clamp(field, -supportRadius, surfaceRadius);
}

#endif
