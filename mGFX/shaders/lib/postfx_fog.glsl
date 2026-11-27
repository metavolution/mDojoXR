// shaders/lib/postfx_fog.glsl — volumetric / atmospheric-perspective height
// fog for the mGFX HDR post-process pass (Phase 3.7+).
//
// MODEL — single-scattering approximation with Beer-Lambert transmittance:
//
//   transmittance = exp(-(distOptical × heightAttenuation × noiseScale))
//   fogMix        = (1 − transmittance) × strength
//   output        = mix(linearHDR, fogColor + inScatter, fogMix)
//
// Two density terms multiply:
//   * Atmospheric perspective: linear-in-distance on the view ray.
//   * Height fog: exponential decay above `baseHeight`. A fragment that is
//     far AND low is foggier than either alone.
//
// Why mix *before* tonemap? The fog colour is a radiance contribution — it
// should pass through the same exposure + curve as the rest of the scene,
// otherwise dark fog reads as a flat post multiply rather than real distant
// light.
//
// `volParams.x == 0` is the bit-identical bypass — the engine zeroes it when
// `quality.volumetricLightingEnabled = false`. Sky pixels (depth ≈ 1.0)
// extend the ray to depth=0.999 so a hazy horizon reads naturally instead of
// forming a hard disc against the fog colour.
//
// Cost: 1 depth tap (cache-warm from AO) + 1 mat4 mult + 2 exp() calls —
// sub-microsecond at 1080p; cheap enough to leave on at every quality tier.
//
// SCOPE — post.frag-scoped. References:
//   view.volParams, view.volTint, view.eyePosWorld,
//   view.sunDirParam, view.sunColorScatter  (ViewBlock)
//   reconstructWorldPos(), kSsrEps (postfx_common.glsl)
//
// USAGE — include after postfx_common.glsl:
//   #include "lib/postfx_fog.glsl"

#ifndef MGFX_SHADERS_LIB_POSTFX_FOG_GLSL
#define MGFX_SHADERS_LIB_POSTFX_FOG_GLSL

// ─── Procedural 3D value-noise ────────────────────────────────────────────
//
// Trig-free, branch-free integer-permutation hash on a 3D world-space
// coordinate — adapted from "Hash without Sine" (David Hoskins). Used to
// modulate fog density so the height-fog envelope reads as actual *volume*
// rather than a smooth analytic gradient.
float hash13(vec3 p) {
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
    float n000 = hash13(i + vec3(0.0, 0.0, 0.0));
    float n100 = hash13(i + vec3(1.0, 0.0, 0.0));
    float n010 = hash13(i + vec3(0.0, 1.0, 0.0));
    float n110 = hash13(i + vec3(1.0, 1.0, 0.0));
    float n001 = hash13(i + vec3(0.0, 0.0, 1.0));
    float n101 = hash13(i + vec3(1.0, 0.0, 1.0));
    float n011 = hash13(i + vec3(0.0, 1.0, 1.0));
    float n111 = hash13(i + vec3(1.0, 1.0, 1.0));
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
// scatter (sun halo); g<0 back-scatter. Returns the dimensionless phase
// weight — the 1/(4π) normalisation is folded out since we use it as a
// weight on the in-scatter contribution and authors dial total brightness
// via `sunColorScatter.w`. g is clamped to (-0.99, 0.99) to keep the
// denominator well-conditioned at the singular poles.
float henyeyGreenstein(float cosTheta, float g) {
    float gC  = clamp(g, -0.99, 0.99);
    float g2  = gC * gC;
    float den = 1.0 + g2 - 2.0 * gC * cosTheta;
    return (1.0 - g2) / max(pow(den, 1.5), 1e-6);
}

// ─── Height fog + atmospheric perspective + Mie in-scatter ───────────────
vec3 applyHeightFog(vec3 linear, vec2 uv, float centerDepth) {
    float strength = view.volParams.x;
    if (strength <= 0.0) return linear;

    // For sky pixels (depth ≈ 1.0): extend the ray to depth=0.999 rather than
    // returning identity — keeps the horizon hazy without a hard sky boundary.
    float dForReco = centerDepth >= 0.9999 ? 0.999 : centerDepth;
    vec3  wp       = reconstructWorldPos(uv, dForReco);

    // Atmospheric-perspective term: Beer-Lambert on view-ray distance.
    float dist      = distance(view.eyePosWorld.xyz, wp);
    float distSigma = max(view.volParams.z, 0.0);
    float distOpt   = dist * distSigma;

    // Height-fog term: exponential decay above `baseHeight`. Fragments below
    // baseHeight get the full density; above it attenuates by exp(−Δy·falloff).
    float baseY      = view.volParams.w;
    float falloff    = max(view.volParams.y, 0.0);
    float dy         = max(wp.y - baseY, 0.0);
    float heightAtten = exp(-dy * falloff);

    // Phase 3.7+ — procedural noise modulator. `volTint.w` (noiseAmplitude)
    // in [0,1]: 0 = pure analytic envelope; 0.5 = gently clumpy mist; 1 =
    // strongly clumpy fog. Sampled at the eye→fragment midpoint so the noise
    // reads as a volume property rather than a surface smear. Re-biased to
    // (1 − amp/2 .. 1 + amp/2) so amp=0 is a bit-identical bypass.
    float noiseAmp = clamp(view.volTint.w, 0.0, 1.0);
    float densityScale = 1.0;
    if (noiseAmp > 0.0) {
        vec3  mid = mix(view.eyePosWorld.xyz, wp, 0.5);
        float n   = fogNoise(mid);                       // [0..1]
        densityScale = 1.0 + noiseAmp * (n * 2.0 - 1.0) * 0.5;
    }

    // Combined Beer-Lambert transmittance on the full view segment.
    float optical = distOpt * heightAtten * densityScale;
    float trans   = exp(-optical);
    float fogMix  = (1.0 - trans) * clamp(strength, 0.0, 1.0);

    // Phase 3.7+ — Mie in-scatter from the first directional light (sun).
    // Adds a directional halo into the fog tint proportional to the
    // Henyey-Greenstein phase at the view-to-sun angle. g ≈ 0.7 = calm
    // forward-scatter peak (~30°) without the singular pole at g→1.
    // No per-step ray march: the single-scattering phase weight is cheap.
    vec3 inScatter = vec3(0.0);
    float scatterStrength = view.sunColorScatter.w;
    if (scatterStrength > 0.0) {
        vec3  V        = normalize(wp - view.eyePosWorld.xyz);
        float cosTheta = clamp(dot(V, view.sunDirParam.xyz), -1.0, 1.0);
        float phase    = henyeyGreenstein(cosTheta, view.sunDirParam.w);
        inScatter      = view.sunColorScatter.xyz * phase * scatterStrength;
    }

    // Both fog tint and in-scatter halo are gated by `fogMix` so they share
    // the same density envelope. Mixed in linear HDR pre-tonemap so the
    // bright sun halo rolls off through the tonemap curve like every other
    // radiance source.
    vec3 fogColor = view.volTint.rgb + inScatter;
    return mix(linear, fogColor, fogMix);
}

// The accumulation volume stores radiance and transmittance at the far
// boundary of each logarithmic slice. Its XY domain is the current eye's
// full local view, matching the depth texture and inverse view projection.
vec3 applyFroxelFog(vec3 linear, vec2 uv, float depth, float exposure) {
    float strength = clamp(view.volParams.x, 0.0, 1.0);
    if (strength <= 0.0) return linear;

    const float zNear = 0.1;
    const float zFar = 100.0;
    float viewDepth = zFar; // Background sees the full bounded fog column.
    if (!isnan(depth) && !isinf(depth) && depth < 1.0) {
        vec4 farCenter = view.invViewProjection * vec4(0.0, 0.0, 1.0, 1.0);
        vec3 forward = normalize(farCenter.xyz - view.eyePosWorld.xyz * farCenter.w);
        vec3 worldPos = reconstructWorldPos(uv, clamp(depth, 0.0, 1.0));
        viewDepth = dot(worldPos - view.eyePosWorld.xyz, forward);
    }
    if (isnan(viewDepth) || isinf(viewDepth) || viewDepth <= zNear) return linear;

    float slices = float(textureSize(froxelFogMap, 0).z);
    float halfSlice = 0.5 / slices;
    float slice = clamp(log(viewDepth / zNear) / log(zFar / zNear), 0.0, 1.0);
    float sampleZ = clamp(slice - halfSlice, halfSlice, 1.0 - halfSlice);
    vec4 fog = texture(froxelFogMap, vec3(uv, sampleZ));

    // The first stored value is the integral at the first far boundary; the
    // integral at zNear is identity, not the first texel's value.
    float firstBoundary = zNear * pow(zFar / zNear, 1.0 / slices);
    float weight = strength * clamp((viewDepth - zNear) / (firstBoundary - zNear), 0.0, 1.0);
    vec3 fogged = linear * clamp(fog.a, 0.0, 1.0) + max(fog.rgb, vec3(0.0)) * exposure;
    return mix(linear, fogged, weight);
}

#endif // MGFX_SHADERS_LIB_POSTFX_FOG_GLSL
