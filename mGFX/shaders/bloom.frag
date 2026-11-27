// shaders/bloom.frag — HDR bloom mip chain in a single dispatched shader.
//
// Phase 3.0 slice B. One pipeline-tier shader services three logical passes
// via the `passId` push field. The host renders a 5-mip half-res ladder:
//   pass 0 (extract)    HDR full-res → bloom mip 0 (half-res)
//   pass 1 (downsample) bloom mip i-1 → bloom mip i, for i in 1..N-1
//   pass 2 (upsample)   bloom mip i+1 → bloom mip i, additive blend, i in N-2..0
//
// Why one shader: the only behavioural variation is the per-tap kernel
// (Karis-weighted bright-pass / Bjørge 13-tap / 9-tap tent). They all share
// the same vertex shader, set/binding layout, and push block, so collapsing
// to one fragment shader cuts pipeline count + descriptor-set churn. Two
// pipelines exist host-side that differ only in blend state:
//   m_bloomCombinePipeline : alpha blend OFF   (used by extract + downsample)
//   m_bloomAdditivePipeline: SRC=ONE, DST=ONE  (used by upsample, where the
//                             destination LOAD-OPs the prior downsample
//                             result and adds the larger-mip contribution)
//
// References:
//   - Jorge Jiménez, "Next Generation Post Processing in Call of Duty:
//     Advanced Warfare" (SIGGRAPH 2014). The 13-tap dual filter + tent
//     upsample combo originates from that talk.
//   - Karis, "Tone Mapping" (Unreal Engine 4) — the 4-tap weighted average
//     that suppresses fireflies before bright-pass.
//
// The host-side bright-pass cutoff (`thresholdKnee`) is a soft knee: any
// luminance below the cutoff is multiplied by ~0 with a small linear ramp
// across the cutoff, so isolated bright pixels don't pop in/out as scene
// luminance crosses the threshold frame-to-frame.
//
// MUST stay numerically aligned with mgfx::pbr::BloomPushConstantBlock and
// the kBloomPass* constants in RenderSchema.h. The validator pins:
//   * a sampler2D at (kBloomSrcSet, kBloomSrcBinding)
//   * a push_constant block referencing `passId` (extract/down/up dispatch
//     drift would otherwise be silent).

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

vec3 sanitizeBloomTap(vec3 c) {
    vec3 safe = mix(mix(c, vec3(0.0), isnan(c)), vec3(0.0), isinf(c));
    return clamp(safe, vec3(0.0), vec3(65504.0));
}

// Internal bloom mips (passId 1 downsample and passId 2 upsample) are already
// sanitized and clamped during pass 0 (bright extract), so only pass 0 pays
// the per-tap isnan/isinf/clamp cost.
vec3 sampleSanitizedAt(vec2 uv) { return sanitizeBloomTap(texture(srcTex, uv).rgb); }
vec3 sampleAt(vec2 uv) { return texture(srcTex, uv).rgb; }

// Karis-weighted average — pulls down outliers before knee so a single
// near-infinite specular pixel doesn't dominate the bloom ladder.
vec3 karisAverage(vec3 a, vec3 b, vec3 c, vec3 d) {
    float wa = 1.0 / (1.0 + luma(a));
    float wb = 1.0 / (1.0 + luma(b));
    float wc = 1.0 / (1.0 + luma(c));
    float wd = 1.0 / (1.0 + luma(d));
    float ws = wa + wb + wc + wd;
    return (a * wa + b * wb + c * wc + d * wd) / max(ws, 1e-5);
}

// Soft-knee bright-pass. `thresholdKnee.x` is the cutoff luminance; the
// transition has a fixed half-width of 0.5 (in luminance units) so the
// shader stays push-constant-compact. Output is HDR (no clamp) so the
// downsample chain receives proper energy.
vec3 brightPass(vec3 c, float threshold) {
    float L  = luma(c);
    // Soft knee: ramp from threshold-half to threshold+half, centered.
    const float halfWidth = 0.5;
    float kn  = clamp(L - threshold + halfWidth, 0.0, 2.0 * halfWidth);
    float soft = kn * kn * (3.0 - 2.0 * kn / max(2.0 * halfWidth, 1e-5))
                 / max(2.0 * halfWidth * 2.0 * halfWidth, 1e-5);
    // Hard above threshold, soft within knee, zero below.
    float hard = max(L - threshold, 0.0);
    float contrib = max(hard, soft) / max(L, 1e-5);
    return c * contrib;
}

// Bjørge / Jiménez 13-tap dual filter downsample.
//   centre, 4 inner-box (±1), 8 outer-ring (±2,0 / ±2,±2)
// Five 4-tap groups, each weight 1; the centre tap is shared across the
// four outer groups so it appears 4× — naturally weighted higher.
//
//        (-2,-2)  (0,-2)  (2,-2)
//                ( -1,-1) ( 1,-1)
//        (-2, 0)   centre  (2, 0)
//                ( -1, 1) ( 1, 1)
//        (-2, 2)  (0, 2)  (2, 2)
//
vec3 downsample13(vec2 uv, vec2 px) {
    vec3 a = sampleAt(uv + px * vec2(-1.0, -1.0));
    vec3 b = sampleAt(uv + px * vec2( 1.0, -1.0));
    vec3 c = sampleAt(uv + px * vec2(-1.0,  1.0));
    vec3 d = sampleAt(uv + px * vec2( 1.0,  1.0));

    vec3 e = sampleAt(uv + px * vec2(-2.0, -2.0));
    vec3 f = sampleAt(uv + px * vec2( 0.0, -2.0));
    vec3 g = sampleAt(uv + px * vec2( 2.0, -2.0));
    vec3 h = sampleAt(uv + px * vec2(-2.0,  0.0));
    vec3 m = sampleAt(uv);
    vec3 i = sampleAt(uv + px * vec2( 2.0,  0.0));
    vec3 j = sampleAt(uv + px * vec2(-2.0,  2.0));
    vec3 k = sampleAt(uv + px * vec2( 0.0,  2.0));
    vec3 l = sampleAt(uv + px * vec2( 2.0,  2.0));

    // Five 4-tap groups, each averaged independently then averaged again.
    // The inner box gets weight 0.5; the four outer 4-tap groups share
    // weight 0.5 split evenly. Total weight = 1.0.
    vec3 inner = (a + b + c + d) * 0.25;
    vec3 ne    = (e + f + h + m) * 0.25;
    vec3 nw    = (f + g + i + m) * 0.25;
    vec3 se    = (h + j + k + m) * 0.25;
    vec3 sw    = (i + k + l + m) * 0.25;
    return inner * 0.5 + (ne + nw + se + sw) * 0.125;
}

// 9-tap tent upsample. Soft, fast, and energy-preserving when paired with
// the additive blend on the destination. The host pipeline applies the
// per-mip `intensity` here so the blend pipeline can use SRC=ONE.
vec3 upsampleTent(vec2 uv, vec2 px) {
    vec3 sum = vec3(0.0);
    sum += sampleAt(uv + px * vec2(-1.0, -1.0)) * 1.0;
    sum += sampleAt(uv + px * vec2( 0.0, -1.0)) * 2.0;
    sum += sampleAt(uv + px * vec2( 1.0, -1.0)) * 1.0;
    sum += sampleAt(uv + px * vec2(-1.0,  0.0)) * 2.0;
    sum += sampleAt(uv + px * vec2( 0.0,  0.0)) * 4.0;
    sum += sampleAt(uv + px * vec2( 1.0,  0.0)) * 2.0;
    sum += sampleAt(uv + px * vec2(-1.0,  1.0)) * 1.0;
    sum += sampleAt(uv + px * vec2( 0.0,  1.0)) * 2.0;
    sum += sampleAt(uv + px * vec2( 1.0,  1.0)) * 1.0;
    return sum / 16.0;
}

void main() {
    vec3 result;
    if (pc.passId == 0) {
        // Bright extract — read 4 taps at full HDR resolution and
        // Karis-weight before knee. The 4 taps form a quincunx around
        // vUV at half-mip0-texel offset so the half-res mip 0 receives
        // a properly bandlimited signal.
        vec2 px = pc.srcTexelSize;
        vec3 a = sampleSanitizedAt(vUV + px * vec2(-1.0, -1.0));
        vec3 b = sampleSanitizedAt(vUV + px * vec2( 1.0, -1.0));
        vec3 c = sampleSanitizedAt(vUV + px * vec2(-1.0,  1.0));
        vec3 d = sampleSanitizedAt(vUV + px * vec2( 1.0,  1.0));
        result = brightPass(karisAverage(a, b, c, d), pc.thresholdKnee);
    } else if (pc.passId == 1) {
        result = downsample13(vUV, pc.srcTexelSize);
    } else {
        // Upsample — pre-multiply by intensity so the additive blend
        // pipeline runs with srcFactor = ONE without per-call scaling.
        result = upsampleTent(vUV, pc.srcTexelSize) * pc.intensity;
    }
    outColor = vec4(result, 1.0);
}
