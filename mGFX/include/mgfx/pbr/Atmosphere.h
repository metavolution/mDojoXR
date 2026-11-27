#pragma once
//
// mgfx/pbr/Atmosphere.h — analytical sky model + IBL fallback policy
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — why we have an "atmosphere" at all
// ─────────────────────────────────────────────────────────────────────────────
//
// Image-based lighting (IBL) is amazing when you have a real captured
// cubemap. When you don't — because you're booting the renderer for the
// first time, the asset hasn't loaded yet, or the user picked an "indoor
// neon" preset that doesn't ship a sky map — you need a *fallback*.
//
// Two paths converge here:
//
//   1. **Sky model**: a cheap analytical gradient (zenith → horizon →
//      ground) that gives the diffuse channel a plausible ambient term.
//      Sample in the world direction of the surface normal; you're done.
//
//   2. **IBL fallback gate**: when the runtime IBL cubemap returns ≥0.99
//      luminance (which is the dummy "white-everywhere" texture we bind
//      while the real one loads), the shader switches to the analytical
//      sky for that frame. This lets us start rendering immediately and
//      cross-fade to real IBL when it finishes loading.
//
// The model has five tunables that matter visually:
//
//   horizonTint      colour at the equator
//   zenithTint        colour straight up
//   groundTint        colour straight down (usually a dim brown/gray)
//   worldRadiance     overall HDR brightness multiplier
//   pulse             slow [0..1] modulator for "alive-feeling" preset breathing
//
// `vignette` is separate but lives here because it logically belongs to
// the same per-archetype mood envelope; render-time it's applied during
// post-process tonemap, not during geometry shading.
//
// ─────────────────────────────────────────────────────────────────────────────
//
// References:
//   "Display of the Earth Taking into Account Atmospheric Scattering",
//   Nishita et al. 1993                    — the right way to do this
//   "Hosek-Wilkie Sky Model" 2012          — production-grade analytical sky
// (We don't ship either of those — we use a flat tinted gradient because
//  we're a serious-game runtime, not a flight simulator.)
//
#include <algorithm>
#include <cmath>
#include <cstring>

#include "../math/Types.h"
#include "Celestial.h"

namespace mgfx::pbr {

struct Atmosphere {
    // Linear sRGB tints. Default is a cool dawn-like gradient.
    math::vec3 horizonTint   = math::vec3(0.55f, 0.62f, 0.78f);
    math::vec3 zenithTint    = math::vec3(0.18f, 0.30f, 0.55f);
    math::vec3 groundTint    = math::vec3(0.10f, 0.09f, 0.08f);

    // HDR multiplier. Drives auto-exposure decisions and the brightness
    // of IBL ambient. 1.0 = "comfortable indoor"; outdoor scenes lift
    // to 8-12 to push real-sun saturation into the tonemap roll-off.
    float worldRadiance = 1.0f;

    // Slow modulator for preset-driven breathing. Set externally each
    // frame; the shader uses it to pulse horizonTint/zenithTint blend
    // by ±0.05 or so. Pure aesthetics, no physical meaning.
    float pulse = 0.0f;

    // Post-process vignette strength. 0 = none; 1 = harsh. Travels with
    // the atmosphere because per-archetype JSON authors them as a unit.
    float vignette = 0.0f;

    // ─── Phase 4 — Celestial Augments ────────────────────────────────────
    // Three additive sky components (stars, aurora, galactic core) layered
    // on top of the gradient. Each has a sentinel-zero strength scalar so a
    // default-constructed `Atmosphere{}` produces a *bit-identical* result
    // with the pre-Celestial implementation — `Engine::bakeEnvCubes`'s
    // `m_lastBakedAtmosphere` memcmp idempotence is preserved (every new
    // field is a trivially-comparable POD).
    //
    // The IBL bake (`Engine_IBL.cpp::bakeEnvCubes`) reads the host
    // `sampleAtmosphere` per output texel, so flipping any of these on
    // automatically lights up the night sky inside the irradiance and
    // radiance cubes — i.e., reflections on metals, glass, and any
    // `quality.envIBLEnabled` ambient term pick them up with no shader
    // change. The shader's `sampleAnalyticalSky` fallback (Basic/Standard
    // tier with envIBL off) intentionally does *not* mirror these — they
    // are a tier-gated upgrade, contracted to remain invisible at Basic.

    // Stars: pinpoint pseudo-random pattern hashed on the celestial
    // sphere. `density` ∈ [0, 1] controls fraction of grid cells that
    // host a star; ~0.3 reads as a clear-night sky, ~0.8 as a desert
    // astrophoto. Identity bypass when `starDensity == 0`.
    float starDensity     = 0.0f;
    float starBrightness  = 1.0f;   // multiplier on per-star intensity
    float starTwinkleRate = 0.0f;   // 0 = static; >0 modulates by `pulse`

    // Aurora borealis: animated vertical curtain of color, banded around
    // a low-elevation arc. `auroraStrength` ∈ [0, 1] controls peak
    // brightness; identity bypass at 0.
    float       auroraStrength  = 0.0f;
    math::vec3  auroraTint      = math::vec3(0.20f, 1.00f, 0.45f);  // emerald
    float       auroraBandWidth = 0.25f;     // sin(elev) sigma — wider = softer

    // Galactic core / Milky Way band: a great-circle ridge oriented by
    // `galacticBandNormal`. The default normal points the band roughly
    // along the ecliptic of the dawn-default scene; sci-fi presets often
    // tilt it for visual drama. Identity bypass when `galacticStrength == 0`.
    float       galacticStrength   = 0.0f;
    math::vec3  galacticTint       = math::vec3(0.85f, 0.80f, 1.00f);  // pale lavender
    math::vec3  galacticBandNormal = math::vec3(0.0f, 0.85f, 0.50f);   // tilted axis
};

// Sample the analytical sky in a given world-space direction. Returns
// linear sRGB radiance. Pure host-side reference; the GPU equivalent
// lives in shaders/lib/atmosphere.glsl — see tests/test_sky_parity.cpp
// for the host↔shader equivalence harness (default Atmosphere{},
// gradient branch only — celestial augments are deliberately host-only,
// fenced off by the `missing-sky-celestial-fence` validator pin).
//
// We split the sphere into upper (z > 0 toward zenith) and lower (z < 0
// toward ground) hemispheres and lerp between zenithTint↔horizonTint
// and horizonTint↔groundTint by smoothstep on |dir.z|. The smoothstep
// keeps the horizon band soft instead of a hard line.
inline math::vec3 sampleAtmosphere(const Atmosphere& a, const math::vec3& dirWorld) {
    const float yUp = dirWorld.y;  // we use Y-up; remap if the world is Z-up
    const float t   = math::saturate(yUp);             // 0..1 toward zenith
    const float b   = math::saturate(-yUp);            // 0..1 toward ground

    // Smoothstep to soften horizon — t·t·(3 - 2t)
    const float ts = t * t * (3.0f - 2.0f * t);
    const float bs = b * b * (3.0f - 2.0f * b);

    // Triangular blend: ground · bs + horizon · (1 - ts - bs) + zenith · ts
    const float horizonW = 1.0f - ts - bs;
    const math::vec3 base = (a.groundTint   * bs +
                              a.horizonTint  * horizonW +
                              a.zenithTint   * ts) * a.worldRadiance;

    // Celestial augments — additive over the gradient. Each component
    // returns vec3(0) when its strength scalar is 0, so a default-
    // constructed `Atmosphere{}` produces a bit-identical result with
    // the pre-Celestial implementation. The augments are NOT scaled by
    // worldRadiance — they are HDR pinpoint/curtain/band radiances in
    // their own right; the analytical sky already brightens with
    // worldRadiance. Stars below the horizon are clipped by yUp >= 0
    // (a planet's mass occludes the celestial sphere's lower half —
    // important so the IBL-baked ground hemisphere stays the
    // groundTint blend rather than picking up sub-horizon stars and
    // double-counting them through reflection).
    if (yUp <= 0.0f) {
        return base;
    }
    const math::vec3 stars  = starContribution(dirWorld,
                                                a.starDensity,
                                                a.starBrightness,
                                                a.starTwinkleRate,
                                                a.pulse);
    const math::vec3 aurora = auroraContribution(dirWorld,
                                                  a.auroraStrength,
                                                  a.auroraTint,
                                                  a.auroraBandWidth,
                                                  a.pulse);
    const math::vec3 galaxy = galacticContribution(dirWorld,
                                                    a.galacticStrength,
                                                    a.galacticTint,
                                                    a.galacticBandNormal);
    return base + stars + aurora + galaxy;
}

// Test for the IBL fallback gate. Returns true when the supplied IBL
// luminance probe is "the dummy white texture" — i.e., we should fall
// back to the analytical sky for this frame. Threshold matches the
// original engine: 0.99 catches a 1.0 white texture but allows real
// HDR cubemaps that may sample above 1.0.
inline bool shouldUseIBLFallback(float iblProbeLuminance) {
    return iblProbeLuminance >= 0.99f;
}

// ─────────────────────────────────────────────────────────────────────────────
// Atmosphere keyframe blend
// ─────────────────────────────────────────────────────────────────────────────
//
// Linear-interpolate every animatable field of two atmospheres at parameter
// `t`. Saturates internally — caller drives the schedule. Designed for
// day/night sweeps, weather transitions, and scripted beats where a single
// scalar (game time, narrative phase) drives the whole envelope.
//
// Field choice:
//   - Tints (horizonTint/zenithTint/groundTint, auroraTint, galacticTint)
//     and scalar moods (worldRadiance, vignette, pulse, *Strength, *Width,
//     *Density, *Brightness, *Rate)  →  per-channel linear lerp.
//   - galacticBandNormal  →  great-circle slerp on the unit sphere when both
//     endpoints carry a finite, non-degenerate direction. Falls back to
//     lerp+renormalize for the parallel and antiparallel edge cases. A
//     default-constructed `Atmosphere{}` keeps `galacticBandNormal` stable
//     across blends because both endpoints carry the same direction.
//   - `pulse` is lerped for symmetry, but most callers overwrite it from a
//     per-frame breathing modulator after the blend; it is animatable, just
//     not "authored" the way tints are.
//
// IBL coupling: `Engine_IBL::bakeEnvCubes` reads `sampleAtmosphere` per
// output texel and short-circuits when the input is bit-identical to the
// last bake. Every blended tick produces a fresh fingerprint, so a per-frame
// blend will dirty the cache every frame. For day/night sweeps, drive the
// blend on a coarse cadence (e.g. every 100–250 ms of game time) and clamp
// the IBL bake budget — the same `IBLBakeScheduler` slice that is the next
// frontier handles this naturally.
//
// Default-construction invariant: `blendAtmosphere(Atmosphere{}, Atmosphere{}, t)`
// is bit-identical to `Atmosphere{}` for every `t ∈ [0,1]`. Test pinned in
// tests/test_atmosphere_blend.cpp.
inline Atmosphere blendAtmosphere(const Atmosphere& a, const Atmosphere& b, float t) {
    const float u = math::saturate(t);
    if (u <= 0.0f) {
        return a;
    }
    if (u >= 1.0f) {
        return b;
    }
    if (std::memcmp(&a, &b, sizeof(Atmosphere)) == 0) {
        return a;
    }
    const float v = 1.0f - u;

    auto lerpf = [&](float x, float y) -> float { return v * x + u * y; };
    auto lerp3 = [&](const math::vec3& x, const math::vec3& y) -> math::vec3 {
        return v * x + u * y;
    };

    // Slerp helper for direction vectors. Behaviour:
    //   - either input near-zero magnitude  → fall back to lerp+normalize
    //     of the non-zero side (or zero if both are degenerate)
    //   - parallel (cosθ ≥ 1 - ε)            → lerp+renormalize (stable)
    //   - antiparallel (cosθ ≤ -1 + ε)       → lerp+renormalize (degenerate
    //     midpoint at u=0.5; documented edge case — authoring two opposing
    //     galactic-band normals is unusual and the visual fallback is benign)
    //   - generic                            → great-circle slerp
    auto slerpDir = [](const math::vec3& x, const math::vec3& y, float u_) -> math::vec3 {
        const float xLen2 = glm::dot(x, x);
        const float yLen2 = glm::dot(y, y);
        if (xLen2 < 1e-12f && yLen2 < 1e-12f) {
            return x;  // both degenerate — preserve x's "zero direction"
        }
        if (xLen2 < 1e-12f) return glm::normalize(y);
        if (yLen2 < 1e-12f) return glm::normalize(x);

        const math::vec3 xn = x / std::sqrt(xLen2);
        const math::vec3 yn = y / std::sqrt(yLen2);
        const float cosT = glm::clamp(glm::dot(xn, yn), -1.0f, 1.0f);

        if (cosT > 0.9999f || cosT < -0.9999f) {
            const math::vec3 r = (1.0f - u_) * xn + u_ * yn;
            const float rl2 = glm::dot(r, r);
            return rl2 > 1e-12f ? r / std::sqrt(rl2) : xn;
        }
        const float theta = std::acos(cosT);
        const float sinT  = std::sin(theta);
        const float wA = std::sin((1.0f - u_) * theta) / sinT;
        const float wB = std::sin(u_ * theta)          / sinT;
        return wA * xn + wB * yn;
    };

    Atmosphere out;
    out.horizonTint        = lerp3(a.horizonTint,        b.horizonTint);
    out.zenithTint         = lerp3(a.zenithTint,         b.zenithTint);
    out.groundTint         = lerp3(a.groundTint,         b.groundTint);
    out.worldRadiance      = lerpf(a.worldRadiance,      b.worldRadiance);
    out.pulse              = lerpf(a.pulse,              b.pulse);
    out.vignette           = lerpf(a.vignette,           b.vignette);
    out.starDensity        = lerpf(a.starDensity,        b.starDensity);
    out.starBrightness     = lerpf(a.starBrightness,     b.starBrightness);
    out.starTwinkleRate    = lerpf(a.starTwinkleRate,    b.starTwinkleRate);
    out.auroraStrength     = lerpf(a.auroraStrength,     b.auroraStrength);
    out.auroraTint         = lerp3(a.auroraTint,         b.auroraTint);
    out.auroraBandWidth    = lerpf(a.auroraBandWidth,    b.auroraBandWidth);
    out.galacticStrength   = lerpf(a.galacticStrength,   b.galacticStrength);
    out.galacticTint       = lerp3(a.galacticTint,       b.galacticTint);
    out.galacticBandNormal = slerpDir(a.galacticBandNormal,
                                       b.galacticBandNormal, u);
    return out;
}

// ─── Per-View: AtmosphereBlock ────────────────────────────────────────────
// 64 bytes std140 (4 × vec4). `groundTint` was appended in the
// meshfrag-atmosphere-3tint slice so the analytical-sky shader fallback
// can match the host `pbr::sampleAtmosphere` 3-tint blend instead of a
// 2-tint approximation. groundTint.w marks an explicitly black background;
// mesh/IBL blocks keep that lane zero.
struct AtmosphereBlock {
    math::vec4 horizonTint;             // rgb=tint, a=worldRadiance
    math::vec4 zenithTint;              // rgb=tint, a=pulsePhase
    math::vec4 atmosControl;            // x=worldRadiance dup, y=pulsePhase dup,
                                         // z=rippleIntensity, w=thermalDistortion
    math::vec4 groundTint;              // rgb=tint, a=1 for explicit black background
};
static_assert(sizeof(AtmosphereBlock) == 64, "AtmosphereBlock std140 drift");

// Pure CPU → std140 boundary.  Keep atmospheric payload validation here rather
// than relying on a shader to survive NaNs from authoring, weather, or a stale
// frame buffer. Disabled tiers receive an all-zero sentinel by construction.
inline float sanitizeAtmosphereScalar(float value, float minimum, float maximum) {
    if (!std::isfinite(value)) return 0.0f;
    return std::clamp(value, minimum, maximum);
}

inline math::vec3 sanitizeAtmosphereTint(const math::vec3& tint) {
    return math::vec3(
        sanitizeAtmosphereScalar(tint.x, 0.0f, 65504.0f),
        sanitizeAtmosphereScalar(tint.y, 0.0f, 65504.0f),
        sanitizeAtmosphereScalar(tint.z, 0.0f, 65504.0f));
}

inline AtmosphereBlock packAtmosphereBlock(const Atmosphere& atmosphere,
                                           bool atmosphereEnabled,
                                           bool bakedEnvironmentEnabled,
                                           float environmentMaxLod,
                                           float backgroundSunSuppression = 0.0f) {
    AtmosphereBlock block{};
    if (!atmosphereEnabled) return block;

    const float radiance = sanitizeAtmosphereScalar(atmosphere.worldRadiance, 0.0f, 65504.0f);
    const float pulse = sanitizeAtmosphereScalar(atmosphere.pulse, -1.0f, 1.0f);
    const bool environmentActive = bakedEnvironmentEnabled && std::isfinite(environmentMaxLod) &&
                                   environmentMaxLod > 0.0f;
    const float maxLod = environmentActive
        ? sanitizeAtmosphereScalar(environmentMaxLod, 0.0f, 64.0f) : 0.0f;

    block.horizonTint = math::vec4(sanitizeAtmosphereTint(atmosphere.horizonTint), radiance);
    block.zenithTint  = math::vec4(sanitizeAtmosphereTint(atmosphere.zenithTint), pulse);
    block.atmosControl = math::vec4(radiance, pulse, environmentActive ? 1.0f : 0.0f, maxLod);
    block.groundTint  = math::vec4(sanitizeAtmosphereTint(atmosphere.groundTint),
        sanitizeAtmosphereScalar(backgroundSunSuppression, 0.0f, 1.0f));
    return block;
}

// Bounded diffuse-only consumer: retain the frame-owned gradient ABI without
// enabling environment cubes, celestial terms or post-background modulation.
inline AtmosphereBlock packDirectionalPairAtmosphere(const Atmosphere& atmosphere,
                                                     float strength) {
    strength = sanitizeAtmosphereScalar(strength, 0.0f, 1.0f);
    if (strength == 0.0f) return {};
    auto block = packAtmosphereBlock(atmosphere, true, false, 0.0f);
    block.horizonTint.w *= strength;
    block.atmosControl.x = block.horizonTint.w;
    block.zenithTint.w = block.atmosControl.y = 0.0f;
    return block;
}

// Post background is authored world appearance, independent of mesh ambient
// admission. Its descriptor must never be used by the mesh lighting path.
inline AtmosphereBlock packBackgroundAtmosphereBlock(const Atmosphere& atmosphere) {
    auto block = packAtmosphereBlock(atmosphere, true, false, 0.0f);
    // Distinguish authored black space from an unconfigured zero UBO, whose
    // legacy sky fallback is daylight. Inspect the authored values so malformed
    // inputs sanitized to zero cannot accidentally opt into this background.
    const bool blackBackground = atmosphere.worldRadiance == 0.0f &&
        atmosphere.horizonTint == math::vec3(0.0f) &&
        atmosphere.zenithTint == math::vec3(0.0f) &&
        atmosphere.groundTint == math::vec3(0.0f);
    block.groundTint.w = blackBackground ? 1.0f : 0.0f;
    return block;
}

}  // namespace mgfx::pbr
