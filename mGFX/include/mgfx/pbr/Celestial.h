#pragma once
//
// mgfx/pbr/Celestial.h — additive night-sky augments for the analytical sky
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — what this adds, and why on the host side
// ─────────────────────────────────────────────────────────────────────────────
//
// The base `pbr::Atmosphere` is a smooth zenith→horizon→ground gradient. It
// is a perfect *daytime* model and a perfectly boring night sky: a uniform
// dark blue with no character. Real (and stylised) night skies have three
// recognisable structures the human eye latches onto:
//
//   * Stars        — high-frequency pinpoints scattered ~uniformly on the
//                    celestial sphere, at irregular brightness.
//   * Aurora       — a soft vertical curtain pulsing with elevation, hue
//                    shifting along its arc.
//   * Galactic core — a low-frequency great-circle band; the recognisable
//                    "Milky Way" shape across half of the sky.
//
// All three are *additive* over the base gradient. They share one design
// rule: every contribution function returns `vec3(0)` whenever its strength
// scalar is zero. That preserves P1 sentinel discipline (default-constructed
// `Atmosphere{}` is bit-identical with the pre-Celestial behaviour) and
// keeps the host/IBL contract intact — the IBL bake calls `sampleAtmosphere`
// per output texel; with all strengths at zero, every cube texel is exactly
// what the legacy code produced.
//
// ─── WHY HOST-SIDE ─────────────────────────────────────────────────────────
// `Engine_IBL.cpp::bakeEnvCubes` integrates over the *host* `sampleAtmosphere`
// to fill the irradiance and radiance cubes. So:
//
//   * Adding stars/aurora/galaxy here means polished metals, glass, and
//     mirrors automatically reflect them — no shader change required.
//   * The `m_lastBakedAtmosphere` memcmp dirty-check still works (Atmosphere
//     remains trivially comparable: all fields are floats / vec3).
//   * The shader's analytical-sky fallback (`mesh.frag::sampleAnalyticalSky`)
//     deliberately does *not* mirror the celestial maths. That branch only
//     runs when `quality.envIBLEnabled = false`, i.e. Basic/Standard tier,
//     where the Phase-3.7+ contract is "bit-identical with the legacy
//     gradient". Celestial content is a tier-gated feature: turning on
//     envIBL is what lights up the night sky in reflections.
//
// ─── DETERMINISM ───────────────────────────────────────────────────────────
// Every function below is a pure function of (Atmosphere fields, direction).
// No globals, no time dependency unless `pulse` is wired through. That
// matters because the IBL bake hashes `Atmosphere` byte-for-byte to decide
// whether to skip — non-determinism would break that idempotence.
//
// ─── REFERENCES ─────────────────────────────────────────────────────────────
//   "Procedural Stochastic Textures by Tiling and Blending", Heitz/Neyret 2018
//                                                            — value-noise basis
//   "Real-Time Aurora Borealis", iq / Inigo Quilez (Shadertoy)
//                                                            — sheet-curtain shape
//   Wikipedia: "Galactic plane" / "Aitoff projection"        — band geometry
//

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "../math/Types.h"

namespace mgfx::pbr {

// ─── Hash & noise primitives (deterministic, branch-free) ─────────────────
//
// We avoid pulling a noise dependency for an inline header. The classic
// "fract(sin·dot)" hash is biased on some hardware; we prefer Wang's
// integer hash, which is ~free and produces a uniform float in [0,1) when
// folded with `1.0f / 4294967295.0f`. Independent invocations along x/y/z
// keep correlations invisible to the eye.
inline std::uint32_t wangHash(std::uint32_t k) noexcept {
    k = (k ^ 61u) ^ (k >> 16);
    k *= 9u;
    k ^= (k >> 4);
    k *= 0x27d4eb2du;
    k ^= (k >> 15);
    return k;
}

inline float hash3D(int xi, int yi, int zi, std::uint32_t salt) noexcept {
    constexpr std::uint32_t kInv = 0xFFFFFFFFu;
    const std::uint32_t h = wangHash(static_cast<std::uint32_t>(xi) * 0x9E3779B1u
                                    ^ wangHash(static_cast<std::uint32_t>(yi) * 0x85EBCA6Bu)
                                    ^ wangHash(static_cast<std::uint32_t>(zi) * 0xC2B2AE35u
                                              + salt));
    return static_cast<float>(h) / static_cast<float>(kInv);
}

// ─── Star contribution ────────────────────────────────────────────────────
//
// We grid the celestial sphere by projecting the direction onto a coarse
// integer lattice (the "cell" size sets the sky-density). For each cell the
// hash decides:
//   * whether a star lives in this cell at all (gated by `density`)
//   * the sub-cell offset of the star centre
//   * the per-star intrinsic brightness (Pareto-ish — a few bright, many dim)
//
// Then we measure the dot of the sample direction against the star's
// direction and apply a sharp Gaussian. The result is a clean, twinkly
// starfield with no obvious tiling, and reflects faithfully into prefiltered
// radiance because each star is small enough to sit inside one bake texel
// at mip 0 (a 128² face → ~0.01 sr per texel; star radius ≈ 5e-5 sr).
//
// `pulse` (passed through from `Atmosphere::pulse`) lets twinkleRate animate
// individual stars without re-baking — but the IBL bake is already
// per-frame on `setAtmosphere`, so the bake re-fires whenever pulse drifts.
inline math::vec3 starContribution(const math::vec3& dir,
                                   float density,
                                   float brightness,
                                   float twinkleRate,
                                   float pulse) noexcept {
    if (density <= 0.0f || brightness <= 0.0f) {
        return math::vec3(0.0f);
    }

    // Sphere → coarse cell coordinate. We use `floor(dir * gridScale)` over
    // the 3-component direction (a cube-mapped lattice). gridScale chosen
    // so a unit-vector sphere yields ~16k cells = a believable star count
    // at density=1.
    constexpr float kGridScale = 24.0f;
    const float gx = dir.x * kGridScale;
    const float gy = dir.y * kGridScale;
    const float gz = dir.z * kGridScale;

    // Visit the 8 cells whose lattice points bracket `dir` and accumulate.
    // Each cell either has zero stars (probability `1 - density`) or one
    // star at a hashed sub-cell offset.
    math::vec3 accum(0.0f);
    const int xi0 = static_cast<int>(std::floor(gx));
    const int yi0 = static_cast<int>(std::floor(gy));
    const int zi0 = static_cast<int>(std::floor(gz));
    for (int dx = 0; dx <= 1; ++dx) {
        for (int dy = 0; dy <= 1; ++dy) {
            for (int dz = 0; dz <= 1; ++dz) {
                const int xi = xi0 + dx;
                const int yi = yi0 + dy;
                const int zi = zi0 + dz;

                const float gate = hash3D(xi, yi, zi, 0xA21Cu);
                if (gate > density) continue;

                // Star direction inside this cell — uniform on the cell
                // sphere via two hash uniforms remapped to (azimuth, cos(elev)).
                const float u1 = hash3D(xi, yi, zi, 0xB31Du);
                const float u2 = hash3D(xi, yi, zi, 0xC42Eu);
                const float az = u1 * math::kTwoPi;
                const float cz = u2 * 2.0f - 1.0f;     // [-1, 1]
                const float sz = std::sqrt(std::max(0.0f, 1.0f - cz * cz));
                const math::vec3 starDir(sz * std::cos(az), cz, sz * std::sin(az));

                // Pareto brightness: most stars are dim, a few are bright.
                // log uniform in [0.05, 1.05] — the mean reads as a tasteful
                // dim field with occasional bright pops.
                const float brightHash = hash3D(xi, yi, zi, 0xD53Fu);
                const float intrinsic  = 0.05f + std::pow(brightHash, 6.0f) * 1.0f;

                // Twinkle: per-star phase-shifted sinusoid driven by pulse.
                // Identity at twinkleRate=0 → no animation contribution.
                float twinkle = 1.0f;
                if (twinkleRate > 0.0f) {
                    const float phase = hash3D(xi, yi, zi, 0xE640u) * math::kTwoPi;
                    twinkle = 0.7f + 0.3f * std::sin(pulse * twinkleRate * math::kTwoPi
                                                     + phase);
                }

                // Angular falloff. The exponent fixes star angular size; we
                // use `pow(dot, 4096)` which is a ~0.025 rad full-width
                // half-max — pinpoint at 32×32 irradiance, soft but visible
                // at 128² mip 0 radiance.
                const float d = std::max(0.0f, glm::dot(dir, starDir));
                const float falloff = std::pow(d, 4096.0f);

                // Star colour: slight blue/white shift driven by hash so
                // the field reads as varied stellar classes. White spectrum
                // anchor ≈ G-class sun.
                const float t = hash3D(xi, yi, zi, 0xF751u);
                const math::vec3 colour(
                    0.85f + 0.15f * t,
                    0.90f + 0.10f * (1.0f - t),
                    0.95f + 0.05f * t);

                accum += colour * (intrinsic * brightness * twinkle * falloff);
            }
        }
    }
    return accum;
}

// ─── Aurora contribution ──────────────────────────────────────────────────
//
// Aurora reads as a vertical curtain: bright at a band elevation, fading
// with sin(elevation) above and below. Hue shifts along the band's
// azimuth via a low-frequency wave (so the green core breaks into magenta
// edges, mimicking real OII/N2+ emission lines). We modulate the band by a
// 1D value-noise on azimuth so the curtain has a flickering, "alive" shape
// rather than a uniform belt.
inline math::vec3 auroraContribution(const math::vec3& dir,
                                     float strength,
                                     const math::vec3& tint,
                                     float bandWidth,
                                     float pulse) noexcept {
    if (strength <= 0.0f) return math::vec3(0.0f);

    const float yUp   = math::saturate(dir.y);   // [0..1] toward zenith
    // Band is centred ~30° above horizon. cos-shaped envelope.
    const float bandCenter = 0.45f;              // sin(elevation) = 0.45 → ~27°
    const float w = std::max(bandWidth, 1e-3f);
    const float distToBand = (yUp - bandCenter) / w;
    const float vertical   = std::exp(-distToBand * distToBand);

    // Azimuthal shape: a 1-D value-noise on atan2(z, x). Cheaper than full
    // perlin; samples 4 cell hashes and Hermite-blends between them.
    const float az = std::atan2(dir.z, dir.x);            // [-π, π]
    const float u  = (az + math::kPi) / math::kTwoPi;     // [0, 1)
    const float scale = 7.0f;
    const float fu  = u * scale;
    const int   c0  = static_cast<int>(std::floor(fu));
    const float t   = fu - static_cast<float>(c0);
    const float th  = t * t * (3.0f - 2.0f * t);          // smoothstep
    const float n0  = hash3D(c0,     0, 0, 0xAA01u);
    const float n1  = hash3D(c0 + 1, 0, 0, 0xAA01u);
    const float az_amp = 0.4f + 0.6f * (n0 * (1.0f - th) + n1 * th);

    // Hue swirl — shift the green tint toward magenta on alternating arcs.
    // `sin(2·az)` gives two warm-green/cool-purple lobes per circumference.
    const math::vec3 magenta(1.0f, 0.25f, 0.85f);
    const float hueT = 0.5f + 0.5f * std::sin(az * 2.0f + pulse * 0.8f);
    const math::vec3 colour = (1.0f - 0.35f * hueT) * tint
                            + (0.35f * hueT) * magenta;

    // Slight pulse breathing. Identity (mean=1.0) when pulse=0.
    const float breath = 1.0f + 0.15f * std::sin(pulse * math::kTwoPi);

    return colour * (strength * vertical * az_amp * breath);
}

// ─── Galactic core / Milky Way band ────────────────────────────────────────
//
// A great-circle band aligned to a host-authored axis. Brightness peaks at
// dot(dir, axisPerp) ≈ 0 — i.e. on the band — and falls off as a Gaussian
// in elevation off the band. A second wider Gaussian feathers a "halo".
// Per-direction noise breaks up the smoothness.
inline math::vec3 galacticContribution(const math::vec3& dir,
                                       float strength,
                                       const math::vec3& tint,
                                       const math::vec3& bandNormal) noexcept {
    if (strength <= 0.0f) return math::vec3(0.0f);

    // Normalise the authored band normal once. Caller is allowed to author
    // sloppy axes — degeneracy guard returns zero.
    const float lenN2 = glm::dot(bandNormal, bandNormal);
    if (lenN2 < 1e-8f) return math::vec3(0.0f);
    const math::vec3 N = bandNormal * (1.0f / std::sqrt(lenN2));

    const float dn = std::fabs(glm::dot(dir, N));        // [0, 1]
    // Core: tight Gaussian on dn=0 (right on the band).
    const float core  = std::exp(-dn * dn * 64.0f);
    // Halo: wider falloff blends the band into the surrounding sky.
    const float halo  = std::exp(-dn * dn * 8.0f) * 0.35f;

    // Subtle clumping along the band: sample by direction projected onto a
    // band-tangent. We don't need a stable tangent for this (just any
    // perpendicular reference axis) — clump pattern only needs spatial
    // continuity, not topological consistency.
    const math::vec3 tDir = glm::normalize(dir - N * glm::dot(dir, N));
    const int xi = static_cast<int>(std::floor(tDir.x * 5.0f));
    const int yi = static_cast<int>(std::floor(tDir.y * 5.0f));
    const int zi = static_cast<int>(std::floor(tDir.z * 5.0f));
    const float clump = 0.55f + 0.45f * hash3D(xi, yi, zi, 0xBEEFu);

    return tint * (strength * (core + halo) * clump);
}

}  // namespace mgfx::pbr
