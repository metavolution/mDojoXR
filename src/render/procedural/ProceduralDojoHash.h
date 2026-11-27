#pragma once

// ============================================================================
// ProceduralDojoHash.h — Mathematical Hashing, PRNG, SDF & Periodic Noise Kernel
// ----------------------------------------------------------------------------
// Pure C++23 mathematical foundation for procedural Room01 architecture,
// seamless PBR texture synthesis, and crystal/botanical decoration generation:
//   - FNV-1a + Murmur3/SplitMix64 avalanche string & hierarchical seed hashing
//   - Deterministic SplitMix64 PRNG (`ProceduralDojoRng`)
//   - Torus-periodic 2D gradient/value noise, FBM, and Worley cellular fields
//     (guaranteed C^1 seamless across [0, 1]^2 UV wrap boundaries)
//   - Analytical 2D Signed Distance Functions (chamfered boxes, hexagons,
//     smooth-min bevels) for procedural sci-fi panelling and crystal facets
// ============================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

#include "mgfx/math/Types.h"

namespace mdojo::procedural {

class ProceduralDojoRng {
public:
    explicit constexpr ProceduralDojoRng(std::uint64_t seed) noexcept
        : m_state(seed == 0 ? 0x853c49e6748fea9bULL : seed) {}

    explicit constexpr ProceduralDojoRng(std::string_view seedStr) noexcept
        : ProceduralDojoRng(hashString64(seedStr)) {}

    [[nodiscard]] static constexpr std::uint64_t hashString64(std::string_view str) noexcept {
        std::uint64_t hash = 0xcbf29ce484222325ULL;
        for (char c : str) {
            hash ^= static_cast<std::uint8_t>(c);
            hash *= 0x100000001b3ULL;
        }
        hash ^= hash >> 33u;
        hash *= 0xff51afd7ed558ccdULL;
        hash ^= hash >> 33u;
        return hash == 0 ? 0x853c49e6748fea9bULL : hash;
    }

    [[nodiscard]] static constexpr std::uint64_t mix64(std::uint64_t x) noexcept {
        x += 0x9e3779b97f4a7c15ULL;
        x = (x ^ (x >> 30u)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27u)) * 0x94d049bb133111ebULL;
        return x ^ (x >> 31u);
    }

    [[nodiscard]] static constexpr std::uint64_t combineSeed(
        std::uint64_t baseSeed,
        std::uint64_t salt) noexcept {
        return mix64(baseSeed ^ mix64(salt + 0x9e3779b97f4a7c15ULL));
    }

    [[nodiscard]] static constexpr std::uint64_t combineSeed(
        std::uint64_t baseSeed,
        std::string_view domain) noexcept {
        return combineSeed(baseSeed, hashString64(domain));
    }

    [[nodiscard]] static constexpr std::uint64_t spatialHash2D(
        int ix, int iy, std::uint64_t seed) noexcept {
        const std::uint64_t ux = static_cast<std::uint64_t>(static_cast<std::uint32_t>(ix));
        const std::uint64_t uy = static_cast<std::uint64_t>(static_cast<std::uint32_t>(iy));
        return mix64(seed ^ (ux * 0x9e3779b97f4a7c15ULL) ^ (uy * 0xbf58476d1ce4e5b9ULL));
    }

    [[nodiscard]] constexpr std::uint64_t nextU64() noexcept {
        m_state += 0x9e3779b97f4a7c15ULL;
        std::uint64_t z = m_state;
        z = (z ^ (z >> 30u)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27u)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31u);
    }

    [[nodiscard]] constexpr std::uint32_t nextU32() noexcept {
        return static_cast<std::uint32_t>(nextU64() >> 32u);
    }

    // Returns a float in [0.0, 1.0)
    [[nodiscard]] constexpr float nextFloat01() noexcept {
        constexpr double kInvU64 = 1.0 / 18446744073709551616.0;
        const float value = static_cast<float>(static_cast<double>(nextU64()) * kInvU64);
        // Conversion to float can round values just below one up to one.
        return std::min(value, 0x1.fffffep-1f);
    }

    [[nodiscard]] constexpr float nextFloat(float minVal, float maxVal) noexcept {
        return minVal + (maxVal - minVal) * nextFloat01();
    }

    [[nodiscard]] constexpr int nextInt(int minVal, int maxVal) noexcept {
        if (minVal >= maxVal) return minVal;
        const std::uint64_t span = static_cast<std::uint64_t>(maxVal - minVal + 1);
        return minVal + static_cast<int>(nextU64() % span);
    }

    [[nodiscard]] constexpr bool nextBool(float probability = 0.5f) noexcept {
        return nextFloat01() < probability;
    }

    // Jitters an RGB color by a small random delta while clamping to [0, 1]
    [[nodiscard]] mgfx::math::vec3 jitterColor(const mgfx::math::vec3& base, float delta) noexcept {
        return mgfx::math::vec3(
            std::clamp(base.r + nextFloat(-delta, delta), 0.0f, 1.0f),
            std::clamp(base.g + nextFloat(-delta, delta), 0.0f, 1.0f),
            std::clamp(base.b + nextFloat(-delta, delta), 0.0f, 1.0f)
        );
    }

    [[nodiscard]] constexpr std::uint64_t subSeed(std::string_view purpose) const noexcept {
        return mix64(m_state ^ hashString64(purpose));
    }

    // Base-2 radical inverse (van der Corput sequence) in [0.0, 1.0)
    [[nodiscard]] static constexpr float radicalInverseVdC(std::uint32_t bits) noexcept {
        bits = (bits << 16u) | (bits >> 16u);
        bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
        bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
        bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
        bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
        const float value = static_cast<float>(bits) * 2.3283064365386963e-10f;
        return std::min(value, 0x1.fffffep-1f);
    }

    // Prefix-stable low-discrepancy activation rank in [0.0, 1.0) for an anchor
    // socket `stableId`. Increasing `featureDensity` monotonically activates new
    // anchors without reshuffling or popping existing placements.
    [[nodiscard]] static constexpr float anchorActivationRank01(
        std::uint64_t seed,
        std::uint32_t stableId) noexcept {
        const float vdc = radicalInverseVdC(stableId ^ 0x9E3779B9u);
        const std::uint64_t scramble =
            mix64(seed ^ (static_cast<std::uint64_t>(stableId) * 0xBF58476D1CE4E5B9ULL));
        const float shift =
            static_cast<float>((scramble >> 40u) & 0xFFFFFFu) / static_cast<float>(0x1000000u);
        const float u = vdc + shift;
        // The sum may round to 2, so wrapping alone can still yield 1.
        return std::min(u >= 1.0f ? (u - 1.0f) : u, 0x1.fffffep-1f);
    }

    [[nodiscard]] static constexpr bool isAnchorActiveForDensity(
        std::uint64_t seed,
        std::uint32_t stableId,
        float featureDensity,
        float maxReferenceDensity = 1.60f) noexcept {
        if (featureDensity <= 0.0f) return false;
        const float ref = maxReferenceDensity > 1e-4f ? maxReferenceDensity : 1.60f;
        if (featureDensity >= ref) return true;
        return anchorActivationRank01(seed, stableId) < (featureDensity / ref);
    }

private:
    std::uint64_t m_state = 0x853c49e6748fea9bULL;
};

// ── Mathematical Procedural Field Primitives ────────────────────────────────
namespace math_field {

[[nodiscard]] inline float frac01(float x) noexcept {
    return x - std::floor(x);
}

[[nodiscard]] inline int wrapMod(int x, int period) noexcept {
    const int p = std::max(1, period);
    const int r = x % p;
    return r < 0 ? r + p : r;
}

[[nodiscard]] inline float quinticSmooth(float t) noexcept {
    return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

[[nodiscard]] inline float smoothStep(float edge0, float edge1, float x) noexcept {
    const float denom = std::max(1e-6f, edge1 - edge0);
    const float t = std::clamp((x - edge0) / denom, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

[[nodiscard]] inline float smoothMin(float a, float b, float k) noexcept {
    const float kk = std::max(1e-6f, k);
    const float h = std::clamp(0.5f + 0.5f * (b - a) / kk, 0.0f, 1.0f);
    return (b * (1.0f - h) + a * h) - kk * h * (1.0f - h);
}

// 2D Signed Distance to an axis-aligned box centered at origin with half-extents `b`
[[nodiscard]] inline float sdBox2D(mgfx::math::vec2 p, mgfx::math::vec2 b) noexcept {
    const mgfx::math::vec2 d(std::abs(p.x) - b.x, std::abs(p.y) - b.y);
    const float outX = std::max(d.x, 0.0f);
    const float outY = std::max(d.y, 0.0f);
    return std::sqrt(outX * outX + outY * outY) + std::min(std::max(d.x, d.y), 0.0f);
}

// 2D Signed Distance to a regular hexagon of circumradius `r`
[[nodiscard]] inline float sdHexagon2D(mgfx::math::vec2 p, float r) noexcept {
    constexpr float kX = -0.866025404f; // -sqrt(3)/2
    constexpr float kY =  0.5f;
    constexpr float kZ =  0.577350269f; // 1/sqrt(3)
    p.x = std::abs(p.x);
    p.y = std::abs(p.y);
    const float dotK = std::min(kX * p.x + kY * p.y, 0.0f);
    p.x -= 2.0f * dotK * kX;
    p.y -= 2.0f * dotK * kY;
    const float clampedX = std::clamp(p.x, -kZ * r, kZ * r);
    const float dx = p.x - clampedX;
    const float dy = p.y - r;
    const float dist = std::sqrt(dx * dx + dy * dy);
    return dy < 0.0f ? -dist : dist;
}

// Torus-periodic 2D value noise on [0, 1]^2 with integer tile frequencies (periodU, periodV)
[[nodiscard]] inline float periodicValueNoise2D(
    float u, float v, int periodU, int periodV, std::uint64_t seed) noexcept {
    const int pU = std::max(1, periodU);
    const int pV = std::max(1, periodV);
    const float su = frac01(u) * static_cast<float>(pU);
    const float sv = frac01(v) * static_cast<float>(pV);

    const int ix = static_cast<int>(std::floor(su));
    const int iy = static_cast<int>(std::floor(sv));
    const float fx = su - static_cast<float>(ix);
    const float fy = sv - static_cast<float>(iy);
    const float ux = quinticSmooth(fx);
    const float uy = quinticSmooth(fy);

    auto sampleLattice = [&](int dx, int dy) noexcept {
        const int wx = wrapMod(ix + dx, pU);
        const int wy = wrapMod(iy + dy, pV);
        const std::uint64_t h = ProceduralDojoRng::spatialHash2D(wx, wy, seed);
        return static_cast<float>((h >> 40u) & 0xFFFFFFu) / static_cast<float>(0x1000000u);
    };

    const float c00 = sampleLattice(0, 0);
    const float c10 = sampleLattice(1, 0);
    const float c01 = sampleLattice(0, 1);
    const float c11 = sampleLattice(1, 1);
    const float nx0 = c00 + (c10 - c00) * ux;
    const float nx1 = c01 + (c11 - c01) * ux;
    return nx0 + (nx1 - nx0) * uy;
}

// Multi-octave torus-periodic FBM in [-1, +1]
[[nodiscard]] inline float periodicFbm2D(
    float u, float v, int basePeriodU, int basePeriodV,
    int octaves, float persistence, std::uint64_t seed) noexcept {
    float sum = 0.0f;
    float amp = 1.0f;
    float norm = 0.0f;
    int pU = std::max(1, basePeriodU);
    int pV = std::max(1, basePeriodV);

    for (int o = 0; o < octaves; ++o) {
        const std::uint64_t octSeed = ProceduralDojoRng::combineSeed(seed, static_cast<std::uint64_t>(o));
        const float n = periodicValueNoise2D(u, v, pU, pV, octSeed) * 2.0f - 1.0f;
        sum += amp * n;
        norm += amp;
        amp *= persistence;
        pU *= 2;
        pV *= 2;
    }
    return norm > 0.0f ? (sum / norm) : 0.0f;
}

struct WorleyCell2D {
    float f1 = 1.0f; // Distance to nearest feature point
    float f2 = 1.0f; // Distance to second-nearest feature point
    float edgeDistance() const noexcept { return f2 - f1; }
};

// Torus-periodic 2D Worley cellular distances (f1, f2) on [0, 1]^2
[[nodiscard]] inline WorleyCell2D periodicWorley2D(
    float u, float v, int cellsU, int cellsV, std::uint64_t seed) noexcept {
    const int cU = std::max(1, cellsU);
    const int cV = std::max(1, cellsV);
    const float su = frac01(u) * static_cast<float>(cU);
    const float sv = frac01(v) * static_cast<float>(cV);

    const int ix = static_cast<int>(std::floor(su));
    const int iy = static_cast<int>(std::floor(sv));
    const float fx = su - static_cast<float>(ix);
    const float fy = sv - static_cast<float>(iy);

    float d1Sq = 1e9f;
    float d2Sq = 1e9f;

    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            const int wx = wrapMod(ix + dx, cU);
            const int wy = wrapMod(iy + dy, cV);
            const std::uint64_t h = ProceduralDojoRng::spatialHash2D(wx, wy, seed);
            const float jx = static_cast<float>((h >> 12u) & 0xFFFFu) / 65536.0f;
            const float jy = static_cast<float>((h >> 36u) & 0xFFFFu) / 65536.0f;

            const float px = static_cast<float>(dx) + 0.15f + 0.70f * jx - fx;
            const float py = static_cast<float>(dy) + 0.15f + 0.70f * jy - fy;
            const float distSq = px * px + py * py;
            if (distSq < d1Sq) {
                d2Sq = d1Sq;
                d1Sq = distSq;
            } else if (distSq < d2Sq) {
                d2Sq = distSq;
            }
        }
    }
    return WorleyCell2D{std::sqrt(d1Sq), std::sqrt(d2Sq)};
}

// ── Periodic-Stochastic Architectural Lattice Combinator ────────────────────
// Maps continuous UV [0, 1]^2 into a torus-periodic (periodU x periodV) lattice,
// returning local centered cell coordinates in [-0.5, 0.5]^2, wrapped cell
// indices, and 3 independent per-cell uniform random floats in [0, 1].
struct PeriodicCell2D {
    mgfx::math::vec2 localUv{0.0f, 0.0f}; // centered in [-0.5, 0.5]^2
    int cellX = 0;
    int cellY = 0;
    float rand0 = 0.0f;
    float rand1 = 0.0f;
    float rand2 = 0.0f;
};

[[nodiscard]] inline PeriodicCell2D evalPeriodicCell2D(
    float u, float v, int periodU, int periodV, std::uint64_t seed) noexcept {
    const int pU = std::max(1, periodU);
    const int pV = std::max(1, periodV);
    const float su = frac01(u) * static_cast<float>(pU);
    const float sv = frac01(v) * static_cast<float>(pV);
    const int ix = wrapMod(static_cast<int>(std::floor(su)), pU);
    const int iy = wrapMod(static_cast<int>(std::floor(sv)), pV);
    const float fx = (su - std::floor(su)) - 0.5f;
    const float fy = (sv - std::floor(sv)) - 0.5f;

    const std::uint64_t h = ProceduralDojoRng::spatialHash2D(ix, iy, seed);
    PeriodicCell2D out;
    out.localUv = {fx, fy};
    out.cellX   = ix;
    out.cellY   = iy;
    out.rand0   = static_cast<float>((h >>  8u) & 0xFFFFu) / 65535.0f;
    out.rand1   = static_cast<float>((h >> 24u) & 0xFFFFu) / 65535.0f;
    out.rand2   = static_cast<float>((h >> 40u) & 0xFFFFu) / 65535.0f;
    return out;
}

// 2D Signed Distance to a chamfered sci-fi rectangular hull plate
[[nodiscard]] inline float sdChamferBox2D(
    const mgfx::math::vec2& p,
    const mgfx::math::vec2& halfSize,
    float chamfer) noexcept {
    const mgfx::math::vec2 d = glm::abs(p) - halfSize;
    const float boxDist = glm::length(glm::max(d, mgfx::math::vec2(0.0f))) +
                          std::min(std::max(d.x, d.y), 0.0f);
    const float cutDist = (std::abs(p.x) - halfSize.x + std::abs(p.y) - halfSize.y + chamfer) * 0.70710678f;
    return std::max(boxDist, cutDist);
}

// 2D Signed Distance to a line segment / capsule [a, b] with radius r
[[nodiscard]] inline float sdCapsule2D(
    const mgfx::math::vec2& p,
    const mgfx::math::vec2& a,
    const mgfx::math::vec2& b,
    float radius) noexcept {
    const mgfx::math::vec2 pa = p - a;
    const mgfx::math::vec2 ba = b - a;
    const float h = std::clamp(glm::dot(pa, ba) / std::max(1e-10f, glm::dot(ba, ba)), 0.0f, 1.0f);
    return glm::length(pa - ba * h) - radius;
}

// Quasi-periodic harmonic wave: combines a primary periodic carrier with an
// incommensurate secondary harmonic and seeded phase offset.
[[nodiscard]] inline float quasiPeriodicWave(
    float t, float primaryFreq, float secondaryRatio, std::uint64_t seed) noexcept {
    const std::uint64_t h = ProceduralDojoRng::mix64(seed);
    const float phase0 = static_cast<float>(h & 0xFFFFu) / 65535.0f * 6.2831853f;
    const float phase1 = static_cast<float>((h >> 16u) & 0xFFFFu) / 65535.0f * 6.2831853f;
    return 0.70f * std::sin(t * primaryFreq + phase0) +
           0.30f * std::cos(t * primaryFreq * secondaryRatio + phase1);
}

[[nodiscard]] inline float smootherstep(float edge0, float edge1, float x) noexcept {
    const float denom = std::max(1e-6f, edge1 - edge0);
    const float t = std::clamp((x - edge0) / denom, 0.0f, 1.0f);
    return quinticSmooth(t);
}

[[nodiscard]] inline float sdRoundedBox2D(
    const mgfx::math::vec2& p,
    const mgfx::math::vec2& halfSize,
    float cornerRadius) noexcept {
    const mgfx::math::vec2 q = glm::abs(p) - halfSize + mgfx::math::vec2(cornerRadius);
    return glm::length(glm::max(q, mgfx::math::vec2(0.0f))) +
           std::min(std::max(q.x, q.y), 0.0f) - cornerRadius;
}

// Evaluates a C^1 torus-periodic Kare-sansui (Zen raked gravel garden) wave
// heightfield in [-1, +1] where parallel raked grooves smoothly wrap around
// seeded Sanzon-ishi stone obstacles via smooth-min SDF phase modulation:
//   d(u) = smin_i (||u - c_i|| - r_i)
//   h(u) = exp(-gamma * d) * sin(k_ring * d) + (1 - exp(-gamma * d)) * sin(k_lin * u)
[[nodiscard]] inline float evalKareSansuiWaveHeight(
    float u, float v, std::uint64_t seed) noexcept {
    u = frac01(u);
    v = frac01(v);
    ProceduralDojoRng rng(seed ^ 0x6A09E667F3BCC908ULL);

    const float c0u = rng.nextFloat(0.28f, 0.44f);
    const float c0v = rng.nextFloat(0.32f, 0.52f);
    const float r0  = rng.nextFloat(0.08f, 0.12f);

    const float c1u = rng.nextFloat(0.58f, 0.74f);
    const float c1v = rng.nextFloat(0.50f, 0.68f);
    const float r1  = rng.nextFloat(0.06f, 0.09f);

    auto torusDist = [](float a, float b, float ca, float cb) noexcept {
        float da = std::abs(a - ca);
        float db = std::abs(b - cb);
        if (da > 0.5f) da = 1.0f - da;
        if (db > 0.5f) db = 1.0f - db;
        return std::sqrt(da * da + db * db);
    };

    const float d0 = torusDist(u, v, c0u, c0v) - r0;
    const float d1 = torusDist(u, v, c1u, c1v) - r1;
    const float dSdf = std::max(0.0f, smoothMin(d0, d1, 0.08f));

    constexpr float kRakeFreq = 18.0f * 6.2831853f;
    const float ringEnv  = std::exp(-5.5f * dSdf);
    const float ringWave = std::sin(kRakeFreq * dSdf);
    const float linWave  = std::sin(kRakeFreq * u);
    const float microGrain = 0.14f * periodicFbm2D(u, v, 16, 16, 2, 0.5f, seed ^ 0x9E37ULL);
    return (ringEnv * ringWave + (1.0f - ringEnv) * linWave) * 0.86f + microGrain;
}

}  // namespace math_field

}  // namespace mdojo::procedural
