#pragma once

// *Kare-sansui* Dry-Landscape Zen Raked Gravel & Smooth-Min Stone-Ripple Field
// (`ZenSandField`) for `mgfx::procedural2B`.
//
// Evaluates the continuous heightfield h(x, z), analytical gradient grad h(x, z),
// surface normal n(x, z), and pebble-crest roughness modulation of a Japanese
// Zen rock garden where:
//   1. Multiple moss-boulder islands merge via C1 polynomial smooth-min SDF
//      to form organic shoreline aprons.
//   2. Concentric shoreline rake ripples cos(k_r * d(x)) * exp(-d(x) / lambda)
//      blend smoothly into background directional *Samon* rake grooves
//      (linear parallel ridges, meandering stream waves, or sanctuary circles).

#include <cstdint>
#include <numbers>
#include <vector>

#include "mgfx/math/Types.h"
#include "mgfx/procedural2B/core/SeedTree.h"

namespace mgfx::procedural2B::patterns {

enum class ZenRakeStyle : std::uint8_t {
    LinearParallel    = 0, // Classic straight meditative *Chokusen-mon* grooves
    MeanderingStream  = 1, // Flowing river *Kyokusen-mon* sinusoidal wave grooves
    ConcentricSanctum = 2, // Radial meditation ripple centered on altar/origin
};

struct ZenStoneFootprint {
    math::vec2 center{0.0f};
    math::vec2 radii{0.45f, 0.32f};
    float rotationRadians = 0.0f;
    float apronMoundHeight = 0.045f;
};

struct ZenSandFieldParams {
    ZenRakeStyle rakeStyle = ZenRakeStyle::MeanderingStream;
    math::vec2 rakeDirection{1.0f, 0.0f};
    float grooveWavelength = 0.18f;      // meters between rake tines
    float grooveAmplitude = 0.016f;      // half peak-to-trough groove height (meters)
    float streamMeanderAmplitude = 0.32f;
    float streamMeanderFrequency = 0.45f;

    // Stone island shoreline ripples:
    std::vector<ZenStoneFootprint> stones{};
    float stoneSmoothMinK = 0.35f;
    float stoneRippleWavelength = 0.16f;
    float stoneRippleAmplitude = 0.020f;
    float stoneRippleDecayLength = 1.15f; // exponential transition radius into background rake

    // Fine crushed-granite (*Shirakawa-suna*) micro-grain:
    float pebbleMicroAmplitude = 0.0018f;
    float pebbleFrequency = 26.0f;

    // Opt-in single-pass analytical gradient (default false preserves legacy finite-difference hashes):
    bool analyticalGradient = false;
};

struct ZenSandSample {
    float height = 0.0f;
    math::vec2 gradient{0.0f};          // (dh/dx, dh/dz)
    math::vec3 normal{0.0f, 1.0f, 0.0f};
    float stoneSignedDistance = 1.0e6f; // < 0 under boulder footprint, > 0 in open gravel
    float ridgeCrest01 = 0.5f;          // 0 in groove trough, 1 on illuminated gravel crest
    float roughness = 0.82f;
};

class ZenSandField {
public:
    ZenSandField() = default;
    ZenSandField(ZenSandFieldParams params, const SeedTree& seed);

    [[nodiscard]] const ZenSandFieldParams& params() const noexcept { return m_params; }
    [[nodiscard]] ZenSandSample evaluate(const math::vec2& xz) const noexcept;

private:
    struct PreparedStone {
        math::vec2 center{0.0f};
        float cosNeg = 1.0f;
        float sinNeg = 0.0f;
        math::vec2 radii{0.45f, 0.32f};
        math::vec2 radiiSq{0.2025f, 0.1024f};
        float minRadius = 0.32f;
        float apronMoundHeight = 0.045f;
    };

    [[nodiscard]] float evaluateHeightOnly(const math::vec2& xz,
                                           float* outStoneDist,
                                           float* outCrest01) const noexcept;
    [[nodiscard]] ZenSandSample evaluateAnalytical(const math::vec2& xz) const noexcept;

    ZenSandFieldParams m_params{};
    std::vector<PreparedStone> m_preparedStones{};
    math::vec2 m_rakeDir{1.0f, 0.0f};
    math::vec2 m_rakePerp{0.0f, 1.0f};
    float m_bgWaveLen = 0.18f;
    float m_bgWaveK = (2.0f * std::numbers::pi_v<float>) / 0.18f;
    float m_stoneDecayLen = 1.15f;
    float m_stoneWaveLen = 0.16f;
    float m_stoneWaveK = (2.0f * std::numbers::pi_v<float>) / 0.16f;
    float m_apronDecayLen = 0.16f * 1.35f;
    std::uint32_t m_grainSeed = 0x2B5A4Du;
};

} // namespace mgfx::procedural2B::patterns
