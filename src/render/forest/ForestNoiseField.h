#pragma once

// ============================================================================
// ForestNoiseField.h — Deterministic Mathematical Noise & Vector Fields
// ----------------------------------------------------------------------------
// Provides pure, seed-deterministic procedural noise primitives for the
// algorithmic forest clearing (Waldlichtung) architecture:
//   - Integer avalanche hashes (1D, 2D, 3D)
//   - Smooth 1D / 2D / 3D gradient-value noise in [-1, 1]
//   - Analytical 2D noise partial derivatives (`noise2D_deriv`) for
//     gradient-damped terrain erosion:
//       H(x, z) = sum_i (a_i * n_i) / (1 + kappa * ||sum_j grad(n_j)||^2)
//   - Layered Fractal Brownian Motion (`fbm1D`, `fbm2D`, `fbm3D`)
//   - 2D / 3D Worley cellular noise (`F1`, `F2`, `edge = F2 - F1`) for
//     granite boulder fracture planes and soil stones
//   - 3D Curl / turbulent vector noise field (`curlNoise3D`) for wind and
//     chromodynamic petal flurry simulation
// ============================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "mgfx/math/Types.h"

namespace mdojo::forest {

struct Noise2DDeriv {
    float value = 0.0f;  // in [-1, 1]
    float dx    = 0.0f;  // d(value)/dx
    float dz    = 0.0f;  // d(value)/dz
};

struct WorleySample {
    float f1   = 0.0f;  // distance to nearest feature point
    float f2   = 0.0f;  // distance to second-nearest feature point
    float edge = 0.0f;  // f2 - f1 (0 along cell boundaries/fractures)
};

// ── Deterministic integer avalanche hashes ─────────────────────────────────

[[nodiscard]] inline std::uint32_t hashU32(std::uint32_t x) noexcept {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

[[nodiscard]] inline float hash01(std::uint32_t x) noexcept {
    return static_cast<float>(hashU32(x) >> 8) * (1.0f / 16777216.0f);
}

[[nodiscard]] inline float hash11(std::int32_t x, std::uint32_t seed = 0u) noexcept {
    const std::uint32_t h = hashU32(static_cast<std::uint32_t>(x) * 374761393u + seed * 668265263u);
    return static_cast<float>(h >> 8) * (2.0f / 16777216.0f) - 1.0f;
}

[[nodiscard]] inline std::uint32_t hashCoords2D(
    std::int32_t ix, std::int32_t iz, std::uint32_t seed = 0u) noexcept {
    std::uint32_t h = seed + 0x9e3779b9u;
    h ^= static_cast<std::uint32_t>(ix) * 0x85ebca6bu;
    h = hashU32(h);
    h ^= static_cast<std::uint32_t>(iz) * 0xc2b2ae35u;
    return hashU32(h);
}

[[nodiscard]] inline std::uint32_t hashCoords3D(
    std::int32_t ix, std::int32_t iy, std::int32_t iz, std::uint32_t seed = 0u) noexcept {
    std::uint32_t h = seed + 0x9e3779b9u;
    h ^= static_cast<std::uint32_t>(ix) * 0x85ebca6bu;
    h = hashU32(h);
    h ^= static_cast<std::uint32_t>(iy) * 0xc2b2ae35u;
    h = hashU32(h);
    h ^= static_cast<std::uint32_t>(iz) * 0x27d4eb2fu;
    return hashU32(h);
}

[[nodiscard]] inline float hash21Signed(
    std::int32_t ix, std::int32_t iz, std::uint32_t seed = 0u) noexcept {
    return static_cast<float>(hashCoords2D(ix, iz, seed) >> 8) * (2.0f / 16777216.0f) - 1.0f;
}

[[nodiscard]] inline float hash21Unit(
    std::int32_t ix, std::int32_t iz, std::uint32_t seed = 0u) noexcept {
    return static_cast<float>(hashCoords2D(ix, iz, seed) >> 8) * (1.0f / 16777216.0f);
}

[[nodiscard]] inline mgfx::math::vec2 hash22Unit(
    std::int32_t ix, std::int32_t iz, std::uint32_t seed = 0u) noexcept {
    const std::uint32_t h0 = hashCoords2D(ix, iz, seed);
    const std::uint32_t h1 = hashU32(h0 ^ 0x6c8e9cf5u);
    return mgfx::math::vec2(
        static_cast<float>(h0 >> 8) * (1.0f / 16777216.0f),
        static_cast<float>(h1 >> 8) * (1.0f / 16777216.0f));
}

[[nodiscard]] inline float hash31Signed(
    std::int32_t ix, std::int32_t iy, std::int32_t iz, std::uint32_t seed = 0u) noexcept {
    return static_cast<float>(hashCoords3D(ix, iy, iz, seed) >> 8) * (2.0f / 16777216.0f) - 1.0f;
}

[[nodiscard]] inline mgfx::math::vec3 hash33Unit(
    std::int32_t ix, std::int32_t iy, std::int32_t iz, std::uint32_t seed = 0u) noexcept {
    const std::uint32_t h0 = hashCoords3D(ix, iy, iz, seed);
    const std::uint32_t h1 = hashU32(h0 ^ 0x6c8e9cf5u);
    const std::uint32_t h2 = hashU32(h1 ^ 0xb5297a4du);
    return mgfx::math::vec3(
        static_cast<float>(h0 >> 8) * (1.0f / 16777216.0f),
        static_cast<float>(h1 >> 8) * (1.0f / 16777216.0f),
        static_cast<float>(h2 >> 8) * (1.0f / 16777216.0f));
}

// ── Quintic C2 smoothstep and smoothstep helper ────────────────────────────

[[nodiscard]] inline float quinticFade(float t) noexcept {
    return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

[[nodiscard]] inline float quinticFadeDeriv(float t) noexcept {
    return 30.0f * t * t * (t * (t - 2.0f) + 1.0f);
}

[[nodiscard]] inline float smoothstep01(float edge0, float edge1, float x) noexcept {
    const float denom = edge1 - edge0;
    if (std::fabs(denom) < 1e-8f) {
        return x >= edge1 ? 1.0f : 0.0f;
    }
    const float t = std::clamp((x - edge0) / denom, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// ── 1D / 2D / 3D Smooth Noise & Analytical Derivatives ────────────────────

[[nodiscard]] inline float noise1D(float x, std::uint32_t seed = 0u) noexcept {
    const float fx = std::floor(x);
    const auto ix = static_cast<std::int32_t>(fx);
    const float t = x - fx;
    const float u = quinticFade(t);
    const float v0 = hash11(ix, seed);
    const float v1 = hash11(ix + 1, seed);
    return v0 + (v1 - v0) * u;
}

[[nodiscard]] inline Noise2DDeriv noise2D_deriv(
    float x, float z, std::uint32_t seed = 0u) noexcept {
    const float fx = std::floor(x);
    const float fz = std::floor(z);
    const auto ix = static_cast<std::int32_t>(fx);
    const auto iz = static_cast<std::int32_t>(fz);
    const float tx = x - fx;
    const float tz = z - fz;

    const float u  = quinticFade(tx);
    const float v  = quinticFade(tz);
    const float du = quinticFadeDeriv(tx);
    const float dv = quinticFadeDeriv(tz);

    const float a = hash21Signed(ix,     iz,     seed);
    const float b = hash21Signed(ix + 1, iz,     seed);
    const float c = hash21Signed(ix,     iz + 1, seed);
    const float d = hash21Signed(ix + 1, iz + 1, seed);

    const float k0 = a;
    const float k1 = b - a;
    const float k2 = c - a;
    const float k3 = a - b - c + d;

    Noise2DDeriv out;
    out.value = k0 + k1 * u + k2 * v + k3 * u * v;
    out.dx    = (k1 + k3 * v) * du;
    out.dz    = (k2 + k3 * u) * dv;
    return out;
}

[[nodiscard]] inline float noise2D(float x, float z, std::uint32_t seed = 0u) noexcept {
    return noise2D_deriv(x, z, seed).value;
}

[[nodiscard]] inline float noise3D(
    float x, float y, float z, std::uint32_t seed = 0u) noexcept {
    const float fx = std::floor(x);
    const float fy = std::floor(y);
    const float fz = std::floor(z);
    const auto ix = static_cast<std::int32_t>(fx);
    const auto iy = static_cast<std::int32_t>(fy);
    const auto iz = static_cast<std::int32_t>(fz);

    const float u = quinticFade(x - fx);
    const float v = quinticFade(y - fy);
    const float w = quinticFade(z - fz);

    const float c000 = hash31Signed(ix,     iy,     iz,     seed);
    const float c100 = hash31Signed(ix + 1, iy,     iz,     seed);
    const float c010 = hash31Signed(ix,     iy + 1, iz,     seed);
    const float c110 = hash31Signed(ix + 1, iy + 1, iz,     seed);
    const float c001 = hash31Signed(ix,     iy,     iz + 1, seed);
    const float c101 = hash31Signed(ix + 1, iy,     iz + 1, seed);
    const float c011 = hash31Signed(ix,     iy + 1, iz + 1, seed);
    const float c111 = hash31Signed(ix + 1, iy + 1, iz + 1, seed);

    const float x00 = c000 + (c100 - c000) * u;
    const float x10 = c010 + (c110 - c010) * u;
    const float x01 = c001 + (c101 - c001) * u;
    const float x11 = c011 + (c111 - c011) * u;

    const float y0 = x00 + (x10 - x00) * v;
    const float y1 = x01 + (x11 - x01) * v;
    return y0 + (y1 - y0) * w;
}

[[nodiscard]] inline float noise3D(
    const mgfx::math::vec3& p, std::uint32_t seed = 0u) noexcept {
    return noise3D(p.x, p.y, p.z, seed);
}

// ── Layered Fractal Brownian Motion (fBm) ──────────────────────────────────

[[nodiscard]] inline float fbm1D(
    float x,
    int octaves = 4,
    float lacunarity = 2.02f,
    float gain = 0.5f,
    std::uint32_t seed = 0u) noexcept {
    float sum  = 0.0f;
    float amp  = 0.5f;
    float freq = 1.0f;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * noise1D(x * freq, seed + static_cast<std::uint32_t>(i) * 101u);
        freq *= lacunarity;
        amp *= gain;
    }
    return sum;
}

[[nodiscard]] inline float fbm2D(
    float x,
    float z,
    int octaves = 5,
    float lacunarity = 2.03f,
    float gain = 0.5f,
    std::uint32_t seed = 0u) noexcept {
    float sum = 0.0f;
    float amp = 0.5f;
    // Domain rotation between octaves suppresses axis-aligned grid artifacts.
    constexpr float kCos = 0.80f;
    constexpr float kSin = 0.60f;
    float px = x;
    float pz = z;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * noise2D(px, pz, seed + static_cast<std::uint32_t>(i) * 131u);
        const float nx = (kCos * px - kSin * pz) * lacunarity;
        const float nz = (kSin * px + kCos * pz) * lacunarity;
        px = nx;
        pz = nz;
        amp *= gain;
    }
    return sum;
}

[[nodiscard]] inline float fbm3D(
    const mgfx::math::vec3& p,
    int octaves = 4,
    float lacunarity = 2.03f,
    float gain = 0.5f,
    std::uint32_t seed = 0u) noexcept {
    float sum  = 0.0f;
    float amp  = 0.5f;
    mgfx::math::vec3 q = p;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * noise3D(q.x, q.y, q.z, seed + static_cast<std::uint32_t>(i) * 197u);
        q = mgfx::math::vec3(
            (0.80f * q.x - 0.60f * q.z) * lacunarity,
            q.y * lacunarity,
            (0.60f * q.x + 0.80f * q.z) * lacunarity);
        amp *= gain;
    }
    return sum;
}

// ── Gradient-Damped Eroded fBm Terrain Basis ───────────────────────────────
// Implements:
//   H(x, z) = sum_{i=0}^{N-1} (a_i * noise(f_i x, f_i z)) /
//                             (1 + kappa * || sum_{j=0}^{i} grad(noise) ||^2)
[[nodiscard]] inline float erodedFbm2D(
    float x,
    float z,
    int octaves = 5,
    float lacunarity = 2.02f,
    float gain = 0.5f,
    float erosionKappa = 0.85f,
    std::uint32_t seed = 0u) noexcept {
    float sum   = 0.0f;
    float amp   = 0.5f;
    float gradX = 0.0f;
    float gradZ = 0.0f;
    constexpr float kCos = 0.80f;
    constexpr float kSin = 0.60f;
    float px = x;
    float pz = z;

    for (int i = 0; i < octaves; ++i) {
        const Noise2DDeriv n = noise2D_deriv(
            px, pz, seed + static_cast<std::uint32_t>(i) * 251u);
        gradX += n.dx;
        gradZ += n.dz;
        const float gradMagSq = gradX * gradX + gradZ * gradZ;
        const float damping   = 1.0f / (1.0f + erosionKappa * gradMagSq);
        sum += amp * n.value * damping;

        const float nx = (kCos * px - kSin * pz) * lacunarity;
        const float nz = (kSin * px + kCos * pz) * lacunarity;
        px = nx;
        pz = nz;
        amp *= gain;
    }
    return sum;
}

// ── 2D / 3D Worley Cellular Noise (for Granite Fracture Planes) ────────────

[[nodiscard]] inline WorleySample worley2D(
    float x, float z, std::uint32_t seed = 0u) noexcept {
    const float fx = std::floor(x);
    const float fz = std::floor(z);
    const auto ix = static_cast<std::int32_t>(fx);
    const auto iz = static_cast<std::int32_t>(fz);
    const float lx = x - fx;
    const float lz = z - fz;

    float d1 = 1e9f;
    float d2 = 1e9f;
    for (int dz = -1; dz <= 1; ++dz) {
        for (int dx = -1; dx <= 1; ++dx) {
            const mgfx::math::vec2 jitter = hash22Unit(ix + dx, iz + dz, seed);
            const float px = static_cast<float>(dx) + jitter.x - lx;
            const float pz = static_cast<float>(dz) + jitter.y - lz;
            const float distSq = px * px + pz * pz;
            if (distSq < d1) {
                d2 = d1;
                d1 = distSq;
            } else if (distSq < d2) {
                d2 = distSq;
            }
        }
    }
    const float f1 = std::sqrt(std::max(0.0f, d1));
    const float f2 = std::sqrt(std::max(0.0f, d2));
    return WorleySample{f1, f2, std::max(0.0f, f2 - f1)};
}

[[nodiscard]] inline WorleySample worley3D(
    const mgfx::math::vec3& p, std::uint32_t seed = 0u) noexcept {
    const float fx = std::floor(p.x);
    const float fy = std::floor(p.y);
    const float fz = std::floor(p.z);
    const auto ix = static_cast<std::int32_t>(fx);
    const auto iy = static_cast<std::int32_t>(fy);
    const auto iz = static_cast<std::int32_t>(fz);
    const mgfx::math::vec3 local(p.x - fx, p.y - fy, p.z - fz);

    float d1 = 1e9f;
    float d2 = 1e9f;
    for (int dz = -1; dz <= 1; ++dz) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const mgfx::math::vec3 jitter =
                    hash33Unit(ix + dx, iy + dy, iz + dz, seed);
                const mgfx::math::vec3 diff =
                    mgfx::math::vec3(static_cast<float>(dx),
                                     static_cast<float>(dy),
                                     static_cast<float>(dz)) +
                    jitter - local;
                const float distSq = glm::dot(diff, diff);
                if (distSq < d1) {
                    d2 = d1;
                    d1 = distSq;
                } else if (distSq < d2) {
                    d2 = distSq;
                }
            }
        }
    }
    const float f1 = std::sqrt(std::max(0.0f, d1));
    const float f2 = std::sqrt(std::max(0.0f, d2));
    return WorleySample{f1, f2, std::max(0.0f, f2 - f1)};
}

// ── 3D Curl / Turbulent Wind Vector Field ──────────────────────────────────
// Combines the trigonometric curl-noise kernel from the specification with a
// secondary spatial harmonic for divergence-free atmospheric swirl.
[[nodiscard]] inline mgfx::math::vec3 curlNoise3D(
    const mgfx::math::vec3& p, float time, std::uint32_t seed = 0u) noexcept {
    const float phase = static_cast<float>(seed & 255u) * 0.02454369f;
    const float t = time + phase;
    const float x = std::sin(p.y * 1.2f + t) * std::cos(p.z * 0.8f) +
                    0.35f * noise3D(p.x * 0.7f, p.y * 0.7f + t * 0.4f, p.z * 0.7f, seed + 17u);
    const float y = std::cos(p.x * 1.5f - t) * std::sin(p.z * 1.1f) +
                    0.25f * noise3D(p.x * 0.7f, p.y * 0.7f, p.z * 0.7f - t * 0.3f, seed + 53u);
    const float z = std::sin(p.x * 0.9f + t) * std::cos(p.y * 1.4f) +
                    0.35f * noise3D(p.x * 0.7f + t * 0.35f, p.y * 0.7f, p.z * 0.7f, seed + 97u);
    return mgfx::math::vec3(x, y, z);
}

// ── Cosine Spectral Palette for Multi-Color Glowing Bell-Flowers ───────────
// C_hue(theta) = a + b * cos(2*pi * (c * theta + d))
// Spans cyan-teal, magenta-rose, warm gold-amber, electric violet, and emerald.
[[nodiscard]] inline mgfx::math::vec3 evalFlowerSpectralColor(
    float phaseTheta, float longitudinalU = 0.5f) noexcept {
    constexpr float kTwoPi = 6.28318530718f;
    const float theta = phaseTheta + 0.14f * (longitudinalU - 0.5f);
    const mgfx::math::vec3 a(0.50f, 0.46f, 0.54f);
    const mgfx::math::vec3 b(0.50f, 0.48f, 0.46f);
    const mgfx::math::vec3 c(1.00f, 1.00f, 1.00f);
    const mgfx::math::vec3 d(0.00f, 0.33f, 0.67f);

    mgfx::math::vec3 col(
        std::clamp(a.x + b.x * std::cos(kTwoPi * (c.x * theta + d.x)), 0.02f, 1.0f),
        std::clamp(a.y + b.y * std::cos(kTwoPi * (c.y * theta + d.y)), 0.02f, 1.0f),
        std::clamp(a.z + b.z * std::cos(kTwoPi * (c.z * theta + d.z)), 0.02f, 1.0f));

    // Power-law chroma shaping keeps the minor channel low so ACES tone-mapping
    // preserves vibrant magenta, violet, cyan-opal, and golden-amber hues.
    col = mgfx::math::vec3(
        std::pow(col.x, 1.45f),
        std::pow(col.y, 1.45f),
        std::pow(col.z, 1.45f));
    return glm::clamp(col, mgfx::math::vec3(0.02f), mgfx::math::vec3(1.0f));
}

}  // namespace mdojo::forest
