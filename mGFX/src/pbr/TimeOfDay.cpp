//
// mgfx/pbr/TimeOfDay.cpp — implementation of the time-of-day driver.
//
// See TimeOfDay.h for the contract. This TU owns:
//
//   1. defaultTimeOfDay()   — the engine's opinionated 4-keyframe day.
//   2. evaluateTimeOfDay()  — wrap, segment, ease, lerp every Atmosphere
//                              field. Pure, deterministic, noexcept.
//
#include "mgfx/pbr/TimeOfDay.h"

#include <cmath>

namespace mgfx::pbr {

namespace {

// Wrap into [0, 1) — handles the seconds-since-midnight / day-length
// pattern without forcing the caller to fmod themselves. Negative inputs
// wrap symmetrically so historic timestamps still produce a sane sky.
inline float wrap01(float t) noexcept {
    double wrapped = static_cast<double>(t);
    wrapped -= std::floor(wrapped);
    if (wrapped >= 1.0) {
        wrapped = 0.0;
    }

    // Canonicalize wrapped values onto a stable fixed-point lattice so
    // `t` and `t + N` evaluate to bit-identical Atmosphere snapshots.
    // Using a power-of-two denominator keeps quarter-day keyframes exact.
    constexpr double kWrapGrid = 1048576.0;  // 2^20
    wrapped = std::round(wrapped * kWrapGrid) / kWrapGrid;
    return static_cast<float>(wrapped);
}

// Cosine ease 0→1: 0.5 - 0.5·cos(π·u). C¹ continuous between segments,
// monotone within each segment (so clamped tints stay clamped — no
// negative-radiance blips at the keyframe boundaries). Cheaper than
// a Catmull-Rom evaluation and "good enough" for sky transitions.
inline float ease(float u) noexcept {
    return 0.5f - 0.5f * std::cos(3.14159265358979323846f * u);
}

inline float lerpf(float a, float b, float u) noexcept {
    return a + (b - a) * u;
}
inline math::vec3 lerp3(const math::vec3& a, const math::vec3& b, float u) noexcept {
    return math::vec3(lerpf(a.x, b.x, u),
                      lerpf(a.y, b.y, u),
                      lerpf(a.z, b.z, u));
}

// Lerp every field of `Atmosphere` between two keyframes. All fields are
// trivially-interpolatable. `galacticBandNormal` is plain-lerped without
// renormalization on purpose: `pbr::galacticContribution` (Celestial.h)
// already normalizes its input axis internally and ignores degenerate
// (~zero-length) normals, AND the default `Atmosphere{}.galacticBandNormal`
// is itself non-unit (length ≈ 0.986). Renormalizing here would break
// the keyframe-identity invariant
//
//      lerpAtmosphere(a, b, 0) ≡ a   (bit-exact, memcmp-stable)
//
// which `evaluateTimeOfDay` and its tests rely on.
Atmosphere lerpAtmosphere(const Atmosphere& a, const Atmosphere& b, float u) noexcept {
    Atmosphere o;

    o.horizonTint     = lerp3(a.horizonTint,     b.horizonTint,     u);
    o.zenithTint      = lerp3(a.zenithTint,      b.zenithTint,      u);
    o.groundTint      = lerp3(a.groundTint,      b.groundTint,      u);
    o.worldRadiance   = lerpf(a.worldRadiance,   b.worldRadiance,   u);
    o.pulse           = lerpf(a.pulse,           b.pulse,           u);
    o.vignette        = lerpf(a.vignette,        b.vignette,        u);

    o.starDensity     = lerpf(a.starDensity,     b.starDensity,     u);
    o.starBrightness  = lerpf(a.starBrightness,  b.starBrightness,  u);
    o.starTwinkleRate = lerpf(a.starTwinkleRate, b.starTwinkleRate, u);

    o.auroraStrength  = lerpf(a.auroraStrength,  b.auroraStrength,  u);
    o.auroraTint      = lerp3(a.auroraTint,      b.auroraTint,      u);
    o.auroraBandWidth = lerpf(a.auroraBandWidth, b.auroraBandWidth, u);

    o.galacticStrength   = lerpf(a.galacticStrength,    b.galacticStrength,    u);
    o.galacticTint       = lerp3(a.galacticTint,        b.galacticTint,        u);
    o.galacticBandNormal = lerp3(a.galacticBandNormal,  b.galacticBandNormal,  u);

    return o;
}

}  // namespace

// ─── Default keyframes ─────────────────────────────────────────────────────
//
// Sentinel discipline (P1): `noon = Atmosphere{}` exactly. The other
// three keyframes drift the scene through a plausible day but always
// return to default at the noon midpoint. So a no-op upgrade — replacing
// `engine.setAtmosphere(Atmosphere{})` with
// `engine.setAtmosphere(evaluateTimeOfDay(defaultTimeOfDay(), 0.5f))` —
// produces a bit-identical scene.
//
// Authored values are illustrative, not physical. They produce a coherent
// dawn-noon-dusk-night arc that exercises the celestial augments
// (stars, aurora, galactic band) at night without bleeding them into the
// day. Designers can swap any keyframe at runtime.
//
TimeOfDayConfig defaultTimeOfDay() noexcept {
    TimeOfDayConfig cfg;

    // ─── midnight (t = 0.00) ───
    // Deep night: dim cool gradient, full star pattern, soft galactic
    // band, modest aurora curtain. worldRadiance dropped to 0.5 so the
    // analytical sky reads as "moonlit" rather than "darkroom".
    cfg.midnight.horizonTint    = math::vec3(0.04f, 0.05f, 0.10f);
    cfg.midnight.zenithTint     = math::vec3(0.01f, 0.01f, 0.04f);
    cfg.midnight.groundTint     = math::vec3(0.02f, 0.02f, 0.03f);
    cfg.midnight.worldRadiance  = 0.5f;
    cfg.midnight.pulse          = 0.0f;
    cfg.midnight.vignette       = 0.40f;
    cfg.midnight.starDensity    = 0.90f;
    cfg.midnight.starBrightness = 1.00f;
    cfg.midnight.starTwinkleRate = 1.00f;
    cfg.midnight.auroraStrength  = 0.35f;
    // auroraTint / auroraBandWidth left at struct defaults (emerald, 0.25)
    cfg.midnight.galacticStrength = 0.55f;
    // galacticTint / galacticBandNormal left at struct defaults

    // ─── dawn (t = 0.25) ───
    // Warm orange horizon ramping into a pale-blue zenith. Stars dim but
    // not quite zero so the ramp toward noon doesn't pop. Aurora and
    // galactic strength fall to zero — they cannot survive sunlight.
    cfg.dawn.horizonTint    = math::vec3(0.95f, 0.55f, 0.30f);
    cfg.dawn.zenithTint     = math::vec3(0.32f, 0.45f, 0.70f);
    cfg.dawn.groundTint     = math::vec3(0.20f, 0.15f, 0.12f);
    cfg.dawn.worldRadiance  = 3.5f;
    cfg.dawn.pulse          = 0.0f;
    cfg.dawn.vignette       = 0.20f;
    cfg.dawn.starDensity    = 0.10f;
    cfg.dawn.starBrightness = 0.20f;
    cfg.dawn.starTwinkleRate = 0.50f;
    cfg.dawn.auroraStrength   = 0.0f;
    cfg.dawn.galacticStrength = 0.0f;

    // ─── noon (t = 0.50) ───  ← sentinel anchor
    // Exact `Atmosphere{}`. Do NOT mutate this keyframe.
    cfg.noon = Atmosphere{};

    // ─── dusk (t = 0.75) ───
    // Red-violet horizon over an indigo zenith. Symmetric to dawn in
    // hue rotation but cooler in saturation. Stars start to bleed in;
    // galactic band returns faintly toward midnight.
    cfg.dusk.horizonTint    = math::vec3(0.90f, 0.40f, 0.45f);
    cfg.dusk.zenithTint     = math::vec3(0.22f, 0.18f, 0.45f);
    cfg.dusk.groundTint     = math::vec3(0.18f, 0.12f, 0.15f);
    cfg.dusk.worldRadiance  = 2.5f;
    cfg.dusk.pulse          = 0.0f;
    cfg.dusk.vignette       = 0.30f;
    cfg.dusk.starDensity    = 0.20f;
    cfg.dusk.starBrightness = 0.30f;
    cfg.dusk.starTwinkleRate = 0.60f;
    cfg.dusk.auroraStrength   = 0.05f;
    cfg.dusk.galacticStrength = 0.10f;

    return cfg;
}

// ─── Evaluation ────────────────────────────────────────────────────────────
//
// Map `t` into one of four quarter-day segments and lerp the bracketing
// keyframes. The fifth slot in `keys[]` aliases `midnight` again so the
// dusk→midnight segment closes the loop without a special case.
//
// Sentinel guarantees (verified in tests/test_time_of_day.cpp):
//   * t == 0.00 → keys[0]   (midnight verbatim)
//   * t == 0.25 → keys[1]   (dawn verbatim)
//   * t == 0.50 → keys[2]   (noon = Atmosphere{} verbatim)
//   * t == 0.75 → keys[3]   (dusk verbatim)
// because `localU = 0` at every keyframe → `ease(0) = 0` → lerp returns A.
//
Atmosphere evaluateTimeOfDay(const TimeOfDayConfig& cfg, float t) noexcept {
    t = wrap01(t);

    const float segF = t * 4.0f;
    int   i = static_cast<int>(std::floor(segF));
    if (i < 0) i = 0;          // guards against fp jitter at t≈0⁻
    if (i > 3) i = 3;           // guards against t == 1 sneaking through
    const float localU = segF - static_cast<float>(i);
    const float u      = ease(localU);

    const Atmosphere* keys[5] = {
        &cfg.midnight,
        &cfg.dawn,
        &cfg.noon,
        &cfg.dusk,
        &cfg.midnight,
    };
    return lerpAtmosphere(*keys[i], *keys[i + 1], u);
}

}  // namespace mgfx::pbr
