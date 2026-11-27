#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <vector>

#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/math/SampledPath2D.h"
#include "mgfx/procedural2B/patterns/PatternGenerationPolicy.h"
#include "mgfx/procedural2B/patterns/WaveInterference.h"

namespace mgfx::procedural2B::patterns {

inline constexpr std::uint32_t kStrataContoursAlgorithmVersion = 1u;
inline constexpr std::size_t kMaxStrataLevels = 12u;

// Immutable mineral / topographic scalar field with exact Jacobian-chained
// domain-warped FBM gradient: grad(F(p)) = J_w(p)^T * grad_w(b(w(p))).
struct StrataField {
    math2B::PatternDomain2D domain;
    math::vec2 center{0.0f};
    math::vec2 tilt{0.35f, 0.18f};
    float radialWeight = 0.55f;
    float fbmWeight = 0.65f;
    float baseFrequency = 1.35f;
    std::uint32_t octaves = 4u;
    float warpAmplitude = 0.28f;
    float warpFrequency = 1.15f;
    std::uint32_t baseSeed = 0x2B05u;
    std::uint32_t warpSeedX = 0x2B16u;
    std::uint32_t warpSeedY = 0x2B27u;
    math::vec2 baseOffset{0.0f};
    math::vec2 warpOffset{0.0f};
    float invRadius2 = 1.0f;
    float amplitudeNorm = 1.0f;
    float maxCyclesPerUnit = 1.0f;
    float gradientBound = 1.0f;

    [[nodiscard]] float evaluateValue(math::vec2 point) const noexcept;
    [[nodiscard]] WaveSample evaluate(math::vec2 point) const noexcept;
};

struct StrataContoursParams {
    math2B::PatternDomain2D domain;
    math::vec2 center{0.0f};

    // Base mineral / topographic potential weights.
    math::vec2 tilt{0.22f, 0.12f};
    float radialWeight = 0.62f;
    float fbmWeight = 0.68f;
    float baseFrequency = 1.35f;
    std::uint32_t octaves = 4u;
    float warpAmplitude = 0.28f;
    float warpFrequency = 1.15f;

    // Marching-Squares extraction grid & iso-level schedule.
    std::uint32_t gridX = 56u;
    std::uint32_t gridY = 56u;
    std::uint32_t levelCount = 7u;
    float minLevel = -0.60f;
    float maxLevel = 0.60f;
    std::uint32_t minSamplesPerContour = 5u;

    // Contour stroke realization.
    float halfWidth = 0.0095f;
    std::uint32_t majorLineEvery = 3u; // every Nth level receives majorWidthScale
    float majorWidthScale = 1.35f;
    float endpointWidthFraction = 0.25f;
    float domainPadding = 0.015f;
};

struct StrataContours {
    StrataField field;
    std::vector<math2B::SampledPath2D> paths;
    PatternGenerationStats stats;
};

[[nodiscard]] std::expected<StrataField, PatternGenerationError>
makeStrataField(const StrataContoursParams& params, const SeedTree& seed);

// Pre-admits a grid/sample-based vector payload envelope and reports the peak
// live vector capacities used during construction in stats. This is not an RSS
// or allocator-overhead bound: std::vector::reserve may grant more capacity
// than requested, which is checked immediately after that allocation.
[[nodiscard]] std::expected<StrataContours, PatternGenerationError>
generateStrataContours(const StrataContoursParams& params, const SeedTree& seed,
                       const PatternGenerationLimits& limits = {});

} // namespace mgfx::procedural2B::patterns
