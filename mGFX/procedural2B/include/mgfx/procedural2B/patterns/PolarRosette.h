#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <vector>

#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/math/SampledPath2D.h"
#include "mgfx/procedural2B/patterns/PatternGenerationPolicy.h"

namespace mgfx::procedural2B::patterns {

inline constexpr std::uint32_t kPolarRosetteAlgorithmVersion = 1u;
inline constexpr std::size_t kMaxRosetteRings = 8u;

// One closed petal ring r(theta) = radius * (1 + amplitude*(cos(psi) + tipHarmonic*cos(2*psi)))
// where psi = petals*theta + petalPhase.
// Brush width pulses in step with the petals: w = halfWidth*(1 + widthPulse*(...)),
// so petal tips read as fuller strokes. tipHarmonic > 0 sharpens lotus (*Hasu*) tips;
// tipHarmonic < 0 carves cleft sakura lobes; amplitude == 0 draws a plain circle.
struct RosetteRing {
    float radius = 0.5f;
    std::uint32_t petals = 8u;
    float amplitude = 0.12f;
    float petalPhase = 0.0f;
    float halfWidth = 0.016f;
    float widthPulse = 0.3f;
    float tipHarmonic = 0.0f;
};

// Default composition: an empty central disc, two alternating 8-petal rings
// (the second offset by half a petal) and a quiet 16-lobed outer ring.
struct PolarRosetteParams {
    math2B::PatternDomain2D domain;
    math::vec2 center{0.0f};
    std::uint32_t ringCount = 3u;
    std::array<RosetteRing, kMaxRosetteRings> rings{{
        {0.30f, 8u, 0.18f, 0.0f, 0.018f, 0.35f, 0.0f},
        {0.50f, 8u, 0.14f, 3.14159265f, 0.020f, 0.30f, 0.0f},
        {0.70f, 16u, 0.05f, 0.0f, 0.016f, 0.20f, 0.0f},
    }};
    // Seeded multiplicative petal-amplitude jitter in [0, 0.5]; zero is exact.
    float amplitudeJitter = 0.1f;
    // Seeded whole-figure rotation, as a fraction of one petal period of ring 0.
    bool seededRotation = true;
    // Maximum local-unit centerline and width interpolation error.
    float maxChordError = 0.002f;
};

struct PolarRosette {
    std::vector<math2B::SampledPath2D> paths;
    PatternGenerationStats stats;
};

// Closed rings, sampled with the fewest points meeting maxChordError for the
// analytic |c''| bound, rounded up to a multiple of the petal count so every
// petal reuses the same radial/width profile. Positions retain float rounding;
// arbitrary petal phases need not place reflection axes on the sample grid.
// Rejects support (width + errors) outside the domain.
[[nodiscard]] std::expected<PolarRosette, PatternGenerationError>
generatePolarRosette(const PolarRosetteParams& params, const SeedTree& seed,
                     const PatternGenerationLimits& limits = {});

} // namespace mgfx::procedural2B::patterns
