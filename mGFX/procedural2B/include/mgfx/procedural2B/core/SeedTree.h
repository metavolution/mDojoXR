#pragma once

// Hierarchical path-addressed deterministic PRNG (`SeedTree`) + low-discrepancy
// van der Corput radical-inverse density ranking for prefix-stable procedural
// synthesis.
//
// Architectural Guarantee:
//   1. Sibling Independence: `root.child("bay/2/bonsai")` hashes ONLY the root
//      key and the path string — never a shared mutable stream counter. Toggling
//      `MGFX_PROC2B_BOTANY=OFF` or changing `FeatureDensity` in one bay leaves
//      every other bay, stone, and circuit trace bit-for-bit identical!
//   2. Prefix-Stable Density Scaling: `densityRank(i)` combines a hashed stream
//      scramble with the base-2 van der Corput radical inverse in [0, 1).
//      Admitting candidates with `densityRank(i) < activeFraction` guarantees
//      that increasing `FeatureDensity` strictly adds new elements without
//      shifting or mutating elements already admitted at lower densities.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string_view>

#include "mgfx/math/Types.h"

namespace mgfx::procedural2B {

class SeedStream {
public:
    explicit constexpr SeedStream(std::uint64_t seed) noexcept
        : m_state(seed != 0ull ? seed : 0x9E3779B97F4A7C15ull) {}

    [[nodiscard]] constexpr std::uint64_t nextU64() noexcept {
        m_state += 0x9E3779B97F4A7C15ull;
        std::uint64_t z = m_state;
        z = (z ^ (z >> 30u)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27u)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31u);
    }

    [[nodiscard]] constexpr std::uint32_t nextU32() noexcept {
        return static_cast<std::uint32_t>(nextU64() >> 32u);
    }

    // Uniform float in [0, 1).
    [[nodiscard]] constexpr float nextFloat01() noexcept {
        const std::uint32_t bits = static_cast<std::uint32_t>(nextU64() >> 40u);
        return static_cast<float>(bits) * (1.0f / 16777216.0f);
    }

    [[nodiscard]] constexpr float range(float lo, float hi) noexcept {
        return lo + (hi - lo) * nextFloat01();
    }

    [[nodiscard]] constexpr std::int32_t rangeInt(std::int32_t lo, std::int32_t hiInclusive) noexcept {
        if (hiInclusive <= lo) return lo;
        const auto span = static_cast<std::uint64_t>(hiInclusive - lo) + 1ull;
        return lo + static_cast<std::int32_t>(nextU64() % span);
    }

    [[nodiscard]] constexpr bool chance(float probability) noexcept {
        if (probability <= 0.0f) return false;
        if (probability >= 1.0f) return true;
        return nextFloat01() < probability;
    }

    [[nodiscard]] inline float gaussian(float mean = 0.0f, float stddev = 1.0f) noexcept {
        const float u1 = std::max(1.0e-7f, nextFloat01());
        const float u2 = nextFloat01();
        const float mag = std::sqrt(-2.0f * std::log(u1));
        const float z0 = mag * std::cos(2.0f * std::numbers::pi_v<float> * u2);
        return mean + z0 * stddev;
    }

    [[nodiscard]] inline math::vec2 unitDisk() noexcept {
        const float r = std::sqrt(nextFloat01());
        const float theta = 2.0f * std::numbers::pi_v<float> * nextFloat01();
        return {r * std::cos(theta), r * std::sin(theta)};
    }

    [[nodiscard]] inline math::vec3 unitSphere() noexcept {
        const float z = range(-1.0f, 1.0f);
        const float phi = 2.0f * std::numbers::pi_v<float> * nextFloat01();
        const float r = std::sqrt(std::max(0.0f, 1.0f - z * z));
        return {r * std::cos(phi), z, r * std::sin(phi)};
    }

private:
    std::uint64_t m_state;
};

class SeedTree {
public:
    explicit constexpr SeedTree(std::uint64_t masterSeed = 0x2B00D01020261030ull) noexcept
        : m_key(mix64(masterSeed ^ 0xA5A5F0F03C3C6969ull)) {}

    [[nodiscard]] constexpr std::uint64_t key() const noexcept { return m_key; }

    // Derive an isolated child SeedTree by hierarchical domain path.
    [[nodiscard]] constexpr SeedTree child(std::string_view domainPath) const noexcept {
        std::uint64_t h = m_key ^ 0xCBF29CE484222325ull;
        for (const char ch : domainPath) {
            h ^= static_cast<std::uint8_t>(ch);
            h *= 0x100000001B3ull;
        }
        return SeedTree(mix64(h), DirectTag{});
    }

    // Derive an isolated indexed child (`parent.indexed("bay", 3)`).
    [[nodiscard]] constexpr SeedTree indexed(std::string_view domain, std::uint64_t idx) const noexcept {
        const SeedTree sub = child(domain);
        return SeedTree(mix64(sub.m_key ^ mix64(idx + 0x9E3779B97F4A7C15ull)), DirectTag{});
    }

    // Open an independent PRNG stream rooted at this node (or optional sub-tag).
    [[nodiscard]] constexpr SeedStream stream(std::string_view streamTag = {}) const noexcept {
        return streamTag.empty() ? SeedStream(m_key) : SeedStream(child(streamTag).m_key);
    }

    // Scrambled base-2 van der Corput radical inverse in [0, 1) for prefix-stable
    // FeatureDensity admission: element `index` has a fixed rank independent of
    // total element count, uniformly distributed across [0, 1).
    [[nodiscard]] constexpr float densityRank(std::uint32_t index) const noexcept {
        std::uint32_t bits = index + 1u;
        bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
        bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
        bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
        bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
        bits = (bits << 16u) | (bits >> 16u);
        const auto scramble = static_cast<std::uint32_t>(m_key ^ (m_key >> 32u));
        const std::uint32_t scrambled = (bits ^ scramble) >> 8u;
        return static_cast<float>(scrambled) * (1.0f / 16777216.0f);
    }

    [[nodiscard]] static constexpr std::uint64_t mix64(std::uint64_t x) noexcept {
        x += 0x9E3779B97F4A7C15ull;
        x = (x ^ (x >> 30u)) * 0xBF58476D1CE4E5B9ull;
        x = (x ^ (x >> 27u)) * 0x94D049BB133111EBull;
        return x ^ (x >> 31u);
    }

private:
    struct DirectTag {};
    constexpr SeedTree(std::uint64_t rawKey, DirectTag) noexcept : m_key(rawKey) {}

    std::uint64_t m_key;
};

} // namespace mgfx::procedural2B
