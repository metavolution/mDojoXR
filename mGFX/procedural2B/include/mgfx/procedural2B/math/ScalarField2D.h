#pragma once

// Analytical 2D scalar & vector fields for `mgfx::procedural2B`:
//   - Periodic gradient noise (integer lattice lookups wrap by period)
//   - Continuous 2D gradient noise with analytical partial derivatives (df/dx, df/dy)
//   - Multi-octave FBM, Ridged Multifractal, and Domain Warping
//   - Divergence-free 2D Curl Velocity Field (dPsi/dy, -dPsi/dx) for mycelium,
//     nebula filaments, wood grain, and raked Zen gravel perturbations.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>

#include "mgfx/math/Types.h"

namespace mgfx::procedural2B::math2B {

struct ScalarSample2D {
    float value = 0.0f;
    math::vec2 gradient{0.0f};
};

[[nodiscard]] inline std::uint32_t hash2D(std::int32_t x, std::int32_t y,
                                          std::uint32_t seed = 0x2B7F4A7Cu) noexcept {
    std::uint32_t h = seed;
    h ^= static_cast<std::uint32_t>(x) * 0x27D4EB2Du;
    h = (h << 15u) | (h >> 17u);
    h ^= static_cast<std::uint32_t>(y) * 0x165667B1u;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13u;
    h *= 0xC2B2AE35u;
    h ^= h >> 16u;
    return h;
}

[[nodiscard]] inline math::vec2 gradientUnit2D(std::int32_t ix, std::int32_t iy,
                                               std::uint32_t seed) noexcept {
    const std::uint32_t h = hash2D(ix, iy, seed);
    const float angle = static_cast<float>(h & 0xFFFFu) *
                        (2.0f * std::numbers::pi_v<float> / 65536.0f);
    return {std::cos(angle), std::sin(angle)};
}

[[nodiscard]] inline constexpr std::int32_t wrapPeriod(std::int32_t v,
                                                       std::int32_t period) noexcept {
    if (period <= 0) return v;
    const std::int32_t m = v % period;
    return m < 0 ? m + period : m;
}

namespace detail {

// A lattice corner and its +1 neighbor must both fit in int32. Compare in
// double: converting INT32_MAX to float can round up to 2^31.
[[nodiscard]] inline bool validNoiseCoordinate(float coordinate) noexcept {
    if (!std::isfinite(coordinate)) return false;
    // Integer endpoints make these equivalent to checking floor(coordinate).
    const double value = static_cast<double>(coordinate);
    return value >= static_cast<double>(std::numeric_limits<std::int32_t>::min()) &&
           value < static_cast<double>(std::numeric_limits<std::int32_t>::max());
}

[[nodiscard]] inline bool validNoisePoint(const math::vec2& p) noexcept {
    return validNoiseCoordinate(p.x) && validNoiseCoordinate(p.y);
}

// Keep the original float multiply and round for representable periods.
[[nodiscard]] inline bool advanceNoisePeriod(std::int32_t& period, float lacunarity) noexcept {
    if (period <= 0) return true;
    const float next = std::round(static_cast<float>(period) * lacunarity);
    if (!std::isfinite(next) ||
        static_cast<double>(next) < static_cast<double>(std::numeric_limits<std::int32_t>::min()) ||
        static_cast<double>(next) > static_cast<double>(std::numeric_limits<std::int32_t>::max())) {
        return false;
    }
    period = static_cast<std::int32_t>(next);
    return true;
}

} // namespace detail

// Quintic Perlin-style 2D gradient noise with exact analytical gradient.
// Each positive period wraps that axis; nonpositive periods leave it unwrapped.
// A nonfinite point or a floor coordinate without an int32 +1 neighbor returns
// {0, (0, 0)}, including in periodic mode. No large-coordinate reduction is implied.
[[nodiscard]] inline ScalarSample2D gradientNoise2D(
    const math::vec2& p,
    std::uint32_t seed = 0x2B01u,
    std::int32_t periodX = 0,
    std::int32_t periodY = 0) noexcept {
    if (!detail::validNoisePoint(p)) return {};
    const float fx = std::floor(p.x);
    const float fy = std::floor(p.y);
    const auto ix0 = static_cast<std::int32_t>(fx);
    const auto iy0 = static_cast<std::int32_t>(fy);
    const std::int32_t ix1 = ix0 + 1;
    const std::int32_t iy1 = iy0 + 1;

    const float tx = p.x - fx;
    const float ty = p.y - fy;

    // Quintic C2 fade: u(t) = 6t^5 - 15t^4 + 10t^3, du(t) = 30t^4 - 60t^3 + 30t^2
    const float ux = tx * tx * tx * (tx * (tx * 6.0f - 15.0f) + 10.0f);
    const float uy = ty * ty * ty * (ty * (ty * 6.0f - 15.0f) + 10.0f);
    const float dux = 30.0f * tx * tx * (tx * (tx - 2.0f) + 1.0f);
    const float duy = 30.0f * ty * ty * (ty * (ty - 2.0f) + 1.0f);

    const std::int32_t wx0 = (periodX > 0) ? wrapPeriod(ix0, periodX) : ix0;
    const std::int32_t wx1 = (periodX > 0) ? wrapPeriod(ix1, periodX) : ix1;
    const std::int32_t wy0 = (periodY > 0) ? wrapPeriod(iy0, periodY) : iy0;
    const std::int32_t wy1 = (periodY > 0) ? wrapPeriod(iy1, periodY) : iy1;

    const math::vec2 g00 = gradientUnit2D(wx0, wy0, seed);
    const math::vec2 g10 = gradientUnit2D(wx1, wy0, seed);
    const math::vec2 g01 = gradientUnit2D(wx0, wy1, seed);
    const math::vec2 g11 = gradientUnit2D(wx1, wy1, seed);

    const math::vec2 d00{tx, ty};
    const math::vec2 d10{tx - 1.0f, ty};
    const math::vec2 d01{tx, ty - 1.0f};
    const math::vec2 d11{tx - 1.0f, ty - 1.0f};

    const float n00 = glm::dot(g00, d00);
    const float n10 = glm::dot(g10, d10);
    const float n01 = glm::dot(g01, d01);
    const float n11 = glm::dot(g11, d11);

    const float k0 = n00;
    const float k1 = n10 - n00;
    const float k2 = n01 - n00;
    const float k3 = n00 - n10 - n01 + n11;

    ScalarSample2D out{};
    out.value = k0 + k1 * ux + k2 * uy + k3 * ux * uy;
    out.gradient = g00 +
                   ux * (g10 - g00) +
                   uy * (g01 - g00) +
                   ux * uy * (g00 - g10 - g01 + g11) +
                   math::vec2(dux * (k1 + k3 * uy), duy * (k2 + k3 * ux));
    return out;
}

// Value-only fast path matching `gradientNoise2D(...).value` bit-for-bit without
// evaluating derivative fade terms or vector gradient interpolants.
[[nodiscard]] inline float gradientNoiseValue2D(
    const math::vec2& p,
    std::uint32_t seed = 0x2B01u,
    std::int32_t periodX = 0,
    std::int32_t periodY = 0) noexcept {
    if (!detail::validNoisePoint(p)) return 0.0f;
    const float fx = std::floor(p.x);
    const float fy = std::floor(p.y);
    const auto ix0 = static_cast<std::int32_t>(fx);
    const auto iy0 = static_cast<std::int32_t>(fy);
    const std::int32_t ix1 = ix0 + 1;
    const std::int32_t iy1 = iy0 + 1;

    const float tx = p.x - fx;
    const float ty = p.y - fy;

    const float ux = tx * tx * tx * (tx * (tx * 6.0f - 15.0f) + 10.0f);
    const float uy = ty * ty * ty * (ty * (ty * 6.0f - 15.0f) + 10.0f);

    const std::int32_t wx0 = (periodX > 0) ? wrapPeriod(ix0, periodX) : ix0;
    const std::int32_t wx1 = (periodX > 0) ? wrapPeriod(ix1, periodX) : ix1;
    const std::int32_t wy0 = (periodY > 0) ? wrapPeriod(iy0, periodY) : iy0;
    const std::int32_t wy1 = (periodY > 0) ? wrapPeriod(iy1, periodY) : iy1;

    const math::vec2 g00 = gradientUnit2D(wx0, wy0, seed);
    const math::vec2 g10 = gradientUnit2D(wx1, wy0, seed);
    const math::vec2 g01 = gradientUnit2D(wx0, wy1, seed);
    const math::vec2 g11 = gradientUnit2D(wx1, wy1, seed);

    const float n00 = glm::dot(g00, math::vec2{tx, ty});
    const float n10 = glm::dot(g10, math::vec2{tx - 1.0f, ty});
    const float n01 = glm::dot(g01, math::vec2{tx, ty - 1.0f});
    const float n11 = glm::dot(g11, math::vec2{tx - 1.0f, ty - 1.0f});

    const float k0 = n00;
    const float k1 = n10 - n00;
    const float k2 = n01 - n00;
    const float k3 = n00 - n10 - n01 + n11;
    return k0 + k1 * ux + k2 * uy + k3 * ux * uy;
}

// Value-only multi-octave FBM matching `fbm2D(...).value` for valid arithmetic.
// The octave count is clamped to [1, 8]. Nonfinite parameters, invalid scaled
// coordinates, unrepresentable period updates or nonfinite octave arithmetic
// return zero for the whole sample, rather than a partial sum. This includes
// updates performed after the last octave by the legacy evaluation order.
// Zero is also a valid noise value; this API does not report admission status.
[[nodiscard]] inline float fbmValue2D(
    const math::vec2& p,
    std::uint32_t octaves = 4u,
    std::uint32_t seed = 0x2B02u,
    float lacunarity = 2.0f,
    float gain = 0.5f,
    std::int32_t basePeriod = 0) noexcept {
    if (!std::isfinite(lacunarity) || !std::isfinite(gain)) return 0.0f;
    float sum = 0.0f;
    float amp = 0.5f;
    float freq = 1.0f;
    float norm = 0.0f;
    std::int32_t period = basePeriod;
    const std::uint32_t clampedOct = std::clamp(octaves, 1u, 8u);
    for (std::uint32_t i = 0; i < clampedOct; ++i) {
        const math::vec2 point = p * freq;
        if (!detail::validNoisePoint(point) || !std::isfinite(amp * freq)) return 0.0f;
        const float v = gradientNoiseValue2D(point, seed + i * 0x9E37u, period, period);
        sum += amp * v;
        norm += amp;
        amp *= gain;
        freq *= lacunarity;
        if (!detail::advanceNoisePeriod(period, lacunarity) || !std::isfinite(sum) ||
            !std::isfinite(norm) || !std::isfinite(amp) || !std::isfinite(freq)) return 0.0f;
    }
    if (norm > 1.0e-6f) {
        sum /= norm;
    }
    return std::isfinite(sum) ? sum : 0.0f;
}

// Multi-octave FBM with analytical gradient accumulation. The same input and
// failure contract as fbmValue2D applies; nonfinite gradient arithmetic also
// returns a zero sample. Periodic seams require compatible octave frequencies
// and period updates, not merely a positive basePeriod.
[[nodiscard]] inline ScalarSample2D fbm2D(
    const math::vec2& p,
    std::uint32_t octaves = 4u,
    std::uint32_t seed = 0x2B02u,
    float lacunarity = 2.0f,
    float gain = 0.5f,
    std::int32_t basePeriod = 0) noexcept {
    if (!std::isfinite(lacunarity) || !std::isfinite(gain)) return {};
    ScalarSample2D sum{};
    float amp = 0.5f;
    float freq = 1.0f;
    float norm = 0.0f;
    std::int32_t period = basePeriod;
    const std::uint32_t clampedOct = std::clamp(octaves, 1u, 8u);
    for (std::uint32_t i = 0; i < clampedOct; ++i) {
        const math::vec2 point = p * freq;
        if (!detail::validNoisePoint(point) || !std::isfinite(amp * freq)) return {};
        const auto s = gradientNoise2D(point, seed + i * 0x9E37u, period, period);
        sum.value += amp * s.value;
        sum.gradient += (amp * freq) * s.gradient;
        norm += amp;
        amp *= gain;
        freq *= lacunarity;
        if (!detail::advanceNoisePeriod(period, lacunarity) || !std::isfinite(sum.value) ||
            !std::isfinite(sum.gradient.x) || !std::isfinite(sum.gradient.y) ||
            !std::isfinite(norm) || !std::isfinite(amp) || !std::isfinite(freq)) return {};
    }
    if (norm > 1.0e-6f) {
        sum.value /= norm;
        sum.gradient /= norm;
    }
    if (!std::isfinite(sum.value) || !std::isfinite(sum.gradient.x) ||
        !std::isfinite(sum.gradient.y)) return {};
    return sum;
}

// Ridged multifractal in [0, 1]. Invalid octave arithmetic returns zero for the
// whole sample. Legacy period doubling is retained only near lacunarity 2.
[[nodiscard]] inline float ridgedFbm2D(
    const math::vec2& p,
    std::uint32_t octaves = 4u,
    std::uint32_t seed = 0x2B03u,
    float lacunarity = 2.05f,
    float gain = 0.52f,
    std::int32_t basePeriod = 0) noexcept {
    if (!std::isfinite(lacunarity) || !std::isfinite(gain)) return 0.0f;
    float sum = 0.0f;
    float amp = 0.5f;
    float freq = 1.0f;
    float weight = 1.0f;
    float norm = 0.0f;
    std::int32_t period = basePeriod;
    const std::uint32_t clampedOct = std::clamp(octaves, 1u, 8u);
    for (std::uint32_t i = 0; i < clampedOct; ++i) {
        const math::vec2 point = p * freq;
        if (!detail::validNoisePoint(point)) return 0.0f;
        const float sv = gradientNoiseValue2D(point, seed + i * 0x517Cu, period, period);
        float signal = 1.0f - std::abs(sv);
        signal *= signal;
        signal *= weight;
        weight = std::clamp(signal * 1.8f, 0.0f, 1.0f);
        sum += signal * amp;
        norm += amp;
        amp *= gain;
        freq *= lacunarity;
        if (period > 0 && std::abs(lacunarity - 2.0f) < 1.0e-3f) {
            if (period > std::numeric_limits<std::int32_t>::max() / 2) return 0.0f;
            period *= 2;
        }
        if (!std::isfinite(sum) || !std::isfinite(norm) || !std::isfinite(amp) ||
            !std::isfinite(freq)) return 0.0f;
    }
    const float result = norm > 1.0e-6f ? sum / norm : 0.0f;
    return std::isfinite(result) ? std::clamp(result, 0.0f, 1.0f) : 0.0f;
}

// Divergence-free 2D curl vector field v = (dPsi/dy, -dPsi/dx).
[[nodiscard]] inline math::vec2 curlNoise2D(
    const math::vec2& p,
    std::uint32_t octaves = 3u,
    std::uint32_t seed = 0x2B04u) noexcept {
    const ScalarSample2D psi = fbm2D(p, octaves, seed);
    return {psi.gradient.y, -psi.gradient.x};
}

// Domain-warped FBM for organic wood grain, moss patches, and mineral veining.
// The returned gradient is the outer FBM gradient at the warped coordinate;
// it does not include the warp Jacobian and is not the derivative with respect
// to p. This legacy behavior is retained for existing consumers.
// Inner FBM calls use the documented zero fallback independently; an invalid
// inner warp sample can therefore still produce a nonzero outer result.
[[nodiscard]] inline ScalarSample2D domainWarpedFbm2D(
    const math::vec2& p,
    float warpAmplitude = 0.45f,
    std::uint32_t octaves = 4u,
    std::uint32_t seed = 0x2B05u) noexcept {
    if (!detail::validNoisePoint(p) || !std::isfinite(warpAmplitude)) return {};
    const float wx = fbmValue2D(p + math::vec2(1.7f, 9.2f), 2u, seed ^ 0x1357u);
    const float wy = fbmValue2D(p + math::vec2(8.3f, 2.8f), 2u, seed ^ 0x2468u);
    const math::vec2 warped = p + warpAmplitude * math::vec2(wx, wy);
    return fbm2D(warped, octaves, seed);
}

} // namespace mgfx::procedural2B::math2B
