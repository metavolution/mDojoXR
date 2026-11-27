// shaders/mobile/bloom_quest.frag — Quest 3 (Adreno 740) lean bloom ladder.
//
// Drop-in replacement for shaders/bloom.frag on Android Basic/Mobile tiers:
// identical set/binding layout, identical push block, identical passId
// dispatch, identical vertex shader (post.vert) and blend state host-side.
// Only the per-pass tap kernels are cheaper:
//   pass 0 (extract)    4 taps Karis bright-pass         (unchanged)
//   pass 1 (downsample) 5 taps dual filter  (was 13)     Bjørge 2015
//   pass 2 (upsample)   4 bilinear taps     (was 9)      exactly equals the
//                       3x3 tent [1 2 1; 2 4 2; 1 2 1]/16 on a LINEAR sampler
//
// REQUIRES the bloom sampler to be VK_FILTER_LINEAR (BloomPass.cpp creates it
// that way). MUST stay aligned with mgfx::pbr::BloomPushConstantBlock.
// See docu/PLAN-QUEST3-MOBILE-HIGH-ROOM01-QUEST-SHADER-VARIANTS-2026-10-21.md.

#version 460

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D srcTex;

layout(push_constant, std430) uniform Push {
    vec2  srcTexelSize;
    float thresholdKnee;
    float intensity;
    int   passId;
    int   _pad0;
    int   _pad1;
    int   _pad2;
} pc;

float luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

// Imported HDR boundary: only pass 0 pays for sanitization.
vec3 sampleSanitizedAt(vec2 uv) {
    vec3 c = texture(srcTex, uv).rgb;
    c = mix(mix(c, vec3(0.0), isnan(c)), vec3(0.0), isinf(c));
    return clamp(c, vec3(0.0), vec3(65504.0));
}

vec3 brightPass(vec3 c, float threshold) {
    float L = luma(c);
    const float halfWidth = 0.5;
    float kn   = clamp(L - threshold + halfWidth, 0.0, 2.0 * halfWidth);
    float soft = kn * kn * (3.0 - 2.0 * kn / (2.0 * halfWidth))
                 / (2.0 * halfWidth * 2.0 * halfWidth);
    float hard = max(L - threshold, 0.0);
    return c * (max(hard, soft) / max(L, 1e-5));
}

void main() {
    const vec2 px = pc.srcTexelSize;
    vec3 result;
    if (pc.passId == 0) {
        vec3 a = sampleSanitizedAt(vUV + px * vec2(-1.0, -1.0));
        vec3 b = sampleSanitizedAt(vUV + px * vec2( 1.0, -1.0));
        vec3 c = sampleSanitizedAt(vUV + px * vec2(-1.0,  1.0));
        vec3 d = sampleSanitizedAt(vUV + px * vec2( 1.0,  1.0));
        float wa = 1.0 / (1.0 + luma(a));
        float wb = 1.0 / (1.0 + luma(b));
        float wc = 1.0 / (1.0 + luma(c));
        float wd = 1.0 / (1.0 + luma(d));
        vec3 karis = (a * wa + b * wb + c * wc + d * wd) / max(wa + wb + wc + wd, 1e-5);
        result = brightPass(karis, pc.thresholdKnee);
    } else if (pc.passId == 1) {
        // Dual-filter downsample: centre x4 + four bilinear corner taps, /8.
        vec3 sum = texture(srcTex, vUV).rgb * 4.0;
        sum += texture(srcTex, vUV + px * vec2(-1.0, -1.0)).rgb;
        sum += texture(srcTex, vUV + px * vec2( 1.0, -1.0)).rgb;
        sum += texture(srcTex, vUV + px * vec2(-1.0,  1.0)).rgb;
        sum += texture(srcTex, vUV + px * vec2( 1.0,  1.0)).rgb;
        result = sum * 0.125;
    } else {
        // Four half-texel bilinear taps == 9-tap tent; intensity folded in so
        // the additive pipeline keeps srcFactor = ONE.
        const vec2 h = px * 0.5;
        vec3 sum = texture(srcTex, vUV + vec2(-h.x, -h.y)).rgb;
        sum += texture(srcTex, vUV + vec2( h.x, -h.y)).rgb;
        sum += texture(srcTex, vUV + vec2(-h.x,  h.y)).rgb;
        sum += texture(srcTex, vUV + vec2( h.x,  h.y)).rgb;
        result = sum * (0.25 * pc.intensity);
    }
    outColor = vec4(result, 1.0);
}
