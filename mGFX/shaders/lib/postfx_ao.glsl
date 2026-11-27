// shaders/lib/postfx_ao.glsl — ambient occlusion kernels for the mGFX
// post-process pass: depth-only SSAO (Phase 3.5) and GTAO-family
// normal-aware AO (Phase 3.7), plus a mode dispatcher.
//
// SCOPE — post.frag-scoped. References:
//   sampler2D depthMap  (binding 2)
//   sampler2D normalMap (binding 3)
//   pc.aoStrength, pc.aoRadius, pc.aoMode  (Push constant)
//   view.eyePosWorld, view.invViewProjection (ViewBlock)
//   reconstructWorldPos(), kSsrEps (postfx_common.glsl)
//
// USAGE — include after postfx_common.glsl:
//   #include "lib/postfx_ao.glsl"

#ifndef MGFX_SHADERS_LIB_POSTFX_AO_GLSL
#define MGFX_SHADERS_LIB_POSTFX_AO_GLSL

// ─── Depth-only SSAO (Phase 3.5) ─────────────────────────────────────────
//
// Single-pass post-process SSAO — no view-space normals, no G-buffer export.
// For each fragment we take 8 disc taps via a golden-angle spiral and count
// the fraction whose depth lies *in front* of the centre by less than an
// `aoRadius`-scaled threshold. That fraction is the occlusion; the returned
// multiplier is `mix(1.0, 1.0 - occlusion, aoStrength)` so `aoStrength == 0`
// is a bit-identical bypass.
//
// Why depth-only and not a full normal-aware SSAO?
//   * A G-buffer normal target is the upgrade path (§7.2 in
//     docs/06-render-quality.md) — mode 1 (GTAO, below) uses it.
//   * 8 depth taps ≈ 1 ms at 1080p on a mid dGPU. The Crytek-style
//     "all geometry above me is an occluder" heuristic is shockingly
//     good at this budget.
//
// Bias / range constants are tuned for the engine's 0.1..100 projection.
// `zC` — centre depth pre-sampled by main() and passed in; the texel is
// fetched once per fragment regardless of which AO mode is active.
float ssaoFactor(vec2 uv, float zC) {
    if (pc.aoStrength <= 0.0) return 1.0;
    // Far-plane / sky → no occluders to consider. Also avoids false-positive
    // occlusion where every neighbour tap lands on near geometry.
    if (zC >= 0.9999) return 1.0;

    vec2 texel = 1.0 / vec2(textureSize(depthMap, 0));
    // ~12-pixel outer disc radius at 1080p; per-tap weight `r` softens spread.
    float pxR = pc.aoRadius * 12.0;

    // Golden-angle (Vogel) spiral — 8 taps spread evenly with no visible
    // banding. No per-pixel rotation jitter: 1-frame smoothing reads as soft
    // AO at this tap count, not noise.
    const float kAngle = 2.39996323;   // 137.5° in radians
    float occ = 0.0;
    for (int i = 0; i < 8; ++i) {
        float r  = (float(i) + 0.5) / 8.0;
        float th = float(i) * kAngle;
        vec2  off = vec2(cos(th), sin(th)) * r * pxR * texel;
        float zT  = texture(depthMap, uv + off).r;

        // delta > 0 → tap is closer to the camera (potential occluder).
        // bias rejects coplanar surfaces; the outer smoothstep drops distant
        // geometry that should not occlude this fragment.
        const float bias = 0.00005;
        const float maxD = 0.005;
        float delta = zC - zT;
        float w = smoothstep(bias, bias + 0.00005, delta)
                * (1.0 - smoothstep(0.0, maxD, delta));
        occ += w;
    }
    occ *= 1.0 / 8.0;
    return mix(1.0, 1.0 - clamp(occ, 0.0, 1.0), pc.aoStrength);
}

// ─── GTAO-family normal-aware AO (Phase 3.7) ─────────────────────────────
//
// Where `ssaoFactor` cannot tell whether a tap sits *above* or *below* the
// centre fragment's tangent plane, `gtaoFactor` reads the world-space normal
// G-buffer at binding 3 and rejects taps whose world-space delta dips below
// the tangent plane. Each accepted tap's contribution is its angle to the
// tangent plane, faded over the world-space sample radius. The result:
//
//   * Coplanar neighbours don't darken the centre.
//   * Edges of round surfaces darken proportionally to curvature.
//   * Sky/empty taps (depth == 1.0) are inert.
//
// This is the Vogel-disc GTAO (16 taps, normal-rejection, world-space falloff)
// — one rung below XeGTAO's full slice integrator but no jitter required. The
// full horizon-search-+cosine-weighted GTAO is a future "AO mode 2" (§7.x).
//
// Cost: 16 depth taps + 1 normal tap + ~16 reconstructWorldPos calls ≈ 3×
// the depth-only kernel. Still sub-millisecond at 1080p on a mid dGPU.
float gtaoFactor(vec2 uv, float zC) {
    if (pc.aoStrength <= 0.0) return 1.0;
    if (zC >= 0.9999) return 1.0;          // sky / no surface

    vec4 nm = texture(normalMap, uv);
    if (dot(nm.xyz, nm.xyz) < 0.25) return 1.0;   // unwritten G-buffer texel
    vec3 N = normalize(nm.xyz);

    vec4  centerClip = view.invViewProjection * vec4(uv * 2.0 - 1.0, zC, 1.0);
    vec3  wp         = centerClip.xyz / max(abs(centerClip.w), kSsrEps)
                     * sign(centerClip.w + kSsrEps);
    vec2  texel      = 1.0 / vec2(textureSize(depthMap, 0));
    // Slightly wider pixel disc than SSAO — normal rejection keeps it calm.
    float pxR        = pc.aoRadius * 24.0;
    // World-space falloff radius; same knob controls "how far we sample" and
    // "how far an occluder still counts". Demo assets are ~1 wu per object.
    float worldR     = max(pc.aoRadius, 1e-3) * 2.0;
    float worldRSq   = worldR * worldR;

    // Hoist linear clip-space differentials for the 16-tap disc so each tap
    // reconstructs its world position via 3 vec4 MADs instead of a full
    // mat4*vec4 multiply (`reconstructWorldPos`).
    vec2  uvStepScale = pxR * texel;
    vec4  clipStepX   = view.invViewProjection[0] * (2.0 * uvStepScale.x);
    vec4  clipStepY   = view.invViewProjection[1] * (2.0 * uvStepScale.y);
    vec4  clipStepZ   = view.invViewProjection[2];

    const float kAngle = 2.39996323;       // golden-angle (137.5°)
    const int   kTaps  = 16;
    float occ  = 0.0;
    float wsum = 0.0;
    for (int i = 0; i < kTaps; ++i) {
        float r   = (float(i) + 0.5) / float(kTaps);
        float th  = float(i) * kAngle;
        vec2  unitOff = vec2(cos(th), sin(th)) * r;
        vec2  sUv = uv + unitOff * uvStepScale;
        // Off-screen taps are inert (clamp would invent occluders at the border).
        if (sUv.x < 0.0 || sUv.x > 1.0 || sUv.y < 0.0 || sUv.y > 1.0) continue;

        float sZ = texture(depthMap, sUv).r;
        if (sZ >= 0.9999) continue;        // sky neighbour — no occluder

        vec4  sampleClip = centerClip
                         + clipStepX * unitOff.x
                         + clipStepY * unitOff.y
                         + clipStepZ * (sZ - zC);
        vec3  sampleWp   = sampleClip.xyz / max(abs(sampleClip.w), kSsrEps)
                         * sign(sampleClip.w + kSsrEps);
        vec3  d    = sampleWp - wp;
        float lSq  = dot(d, d);
        if (lSq < 1e-8 || lSq > worldRSq) continue;
        float invL = inversesqrt(lSq);
        float l    = lSq * invL;

        // Reject taps below the tangent plane — they are *behind* the surface
        // from this hemisphere's POV. A tiny positive bias rejects coplanar
        // floating-point taps without losing real low-angle occluders.
        float ndotd = dot(d, N) * invL;
        if (ndotd <= 0.05) continue;

        // Linear world-space distance falloff: close occluders count more.
        float fall = 1.0 - clamp(l / worldR, 0.0, 1.0);
        occ  += ndotd * fall;
        wsum += fall;
    }
    if (wsum > 0.0) occ /= wsum;
    // 1.5× boost: raw GTAO occlusion lands ≈0.3-0.5 for a calm crevice;
    // the boost calibrates the knob to read the same as the SSAO kernel.
    occ *= 1.5;
    return mix(1.0, 1.0 - clamp(occ, 0.0, 1.0), pc.aoStrength);
}

// AO mode dispatcher. `aoMode == 1` → GTAO; anything else → SSAO baseline.
// Kept as a thin helper so main() reads as a named concept and so the
// validator can grep for `gtaoFactor` to confirm the dispatch is wired.
float ambientOcclusionFactor(vec2 uv, float zC) {
    if (pc.aoMode == 1) return gtaoFactor(uv, zC);
    return ssaoFactor(uv, zC);
}

#endif // MGFX_SHADERS_LIB_POSTFX_AO_GLSL
