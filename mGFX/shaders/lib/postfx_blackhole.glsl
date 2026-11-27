// shaders/lib/postfx_blackhole.glsl
// Phase 73.0 — Screen Space Gravitational Lensing (Black Hole Effect)

#ifndef MGFX_SHADERS_LIB_POSTFX_BLACKHOLE_GLSL
#define MGFX_SHADERS_LIB_POSTFX_BLACKHOLE_GLSL

vec2 applyBlackHoleUV(vec2 uv, vec2 center, float mass, float strength) {
    vec2 dir = uv - center;
    float dist = length(dir);
    if (dist < 0.0001) return uv;
    
    float rs = mass * 0.1;
    float effect = rs / dist;
    float displacement = effect * effect * strength * 0.1;
    
    return uv - (dir / dist) * displacement;
}

float applyBlackHoleFade(vec2 uv, vec2 center, float mass) {
    vec2 dir = uv - center;
    float dist = length(dir);
    float rs = mass * 0.1;
    
    return smoothstep(rs * 0.9, rs * 1.5, dist);
}

#endif
