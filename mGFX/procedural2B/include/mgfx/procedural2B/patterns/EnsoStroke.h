#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>

#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/math/SampledPath2D.h"
#include "mgfx/procedural2B/patterns/PatternGenerationPolicy.h"

namespace mgfx::procedural2B::patterns {

inline constexpr std::uint32_t kEnsoStrokeAlgorithmVersion = 1u;

struct EnsoStrokeParams {
    math2B::PatternDomain2D domain;
    std::size_t samples = 97u;
    math::vec2 center{0.0f};
    float radius = 0.70f;
    float halfWidth = 0.055f;
    float startRadians = 0.4f;
    float gapRadians = 0.65f;
    // Dimensionless fractions of radius and halfWidth respectively.
    float radialVariation = 0.02f;
    float widthVariation = 0.15f;
    float endpointWidthFraction = 0.0f;
    // Maximum local-unit centerline and width interpolation errors.
    float maxChordError = 0.002f;
    float maxWidthError = 0.001f;
};

struct EnsoStroke {
    math2B::SampledPath2D path;
    PatternGenerationStats stats;
};

// Always an open centerline with an unbridged support gap along its angular
// bisector. Generation rejects insufficient sampling, gap clearance, or any
// stroke whose continuous support cannot be certified inside the domain.
[[nodiscard]] std::expected<EnsoStroke, PatternGenerationError>
generateEnsoStroke(const EnsoStrokeParams& params, const SeedTree& seed,
                   const PatternGenerationLimits& limits = {});

} // namespace mgfx::procedural2B::patterns
