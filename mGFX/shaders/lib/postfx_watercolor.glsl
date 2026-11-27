// shaders/lib/postfx_watercolor.glsl
// Phase 51.0 — Screen Space Watercolor Stylization Effect
// Included in post.frag

#ifndef MGFX_SHADERS_LIB_POSTFX_WATERCOLOR_GLSL
#define MGFX_SHADERS_LIB_POSTFX_WATERCOLOR_GLSL

float watercolor_hash(vec2 p) {
    vec3 p3  = fract(vec3(p.xyx) * .1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float watercolor_noise(vec2 x) {
    vec2 p = floor(x);
    vec2 f = fract(x);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(watercolor_hash(p), watercolor_hash(p + vec2(1.0, 0.0)), f.x),
               mix(watercolor_hash(p + vec2(0.0, 1.0)), watercolor_hash(p + vec2(1.0, 1.0)), f.x), f.y);
}

vec3 applyWatercolor(vec3 color, vec2 uv, float strength, float edgeBleed) {
    if (strength <= 0.0) return color;

    vec2 noiseUV = uv * 20.0;
    vec2 offset = vec2(watercolor_noise(noiseUV), watercolor_noise(noiseUV + 100.0)) - 0.5;
    
    vec3 bleedColor = color + color * offset.x * edgeBleed;
    
    float pigment = smoothstep(0.4, 0.6, watercolor_noise(uv * 50.0));
    vec3 pooledColor = mix(bleedColor, bleedColor * 0.8, pigment * edgeBleed);
    
    float luma = dot(pooledColor, vec3(0.299, 0.587, 0.114));
    vec3 washedOut = mix(vec3(luma), pooledColor, 1.2);
    
    return mix(color, clamp(washedOut, 0.0, 1.0), strength);
}

#endif // MGFX_SHADERS_LIB_POSTFX_WATERCOLOR_GLSL
