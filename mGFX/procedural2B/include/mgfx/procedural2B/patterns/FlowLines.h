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

inline constexpr std::uint32_t kFlowLinesAlgorithmVersion = 1u;
inline constexpr std::size_t kMaxFlowPoles = 8u;
inline constexpr std::size_t kMaxFlowStreamlines = 64u;

enum class FlowFieldKind : std::uint8_t {
    // Analytical stream-function curl v = (dPsi/dy, -dPsi/dx) + driftVelocity.
    // Divergence-free by construction so streamlines never collapse into sinks.
    CurlNoise,
    // Superposition of softened vortex / source-sink poles + driftVelocity.
    VortexDipole,
};

struct FlowPole {
    math::vec2 center{0.0f};
    float circulation = 0.65f;   // tangential swirl strength
    float radialStrength = 0.0f; // source (>0) / sink (<0) component
    float coreRadius = 0.18f;    // softening radius > 0 preventing singularities
};

struct FlowLinesParams {
    math2B::PatternDomain2D domain;
    FlowFieldKind fieldKind = FlowFieldKind::CurlNoise;

    // Seed lattice (seedColumns * seedRows <= kMaxFlowStreamlines).
    std::uint32_t seedColumns = 5u;
    std::uint32_t seedRows = 5u;
    float seedJitter = 0.65f; // [0, 1] cell jitter fraction

    // RK2 streamline integration bounds in pattern-local units.
    float stepLength = 0.028f;
    std::uint32_t maxStepsPerLine = 64u;
    std::uint32_t minSamplesPerLine = 8u;
    float minSpeed = 0.02f;

    // Streamline crowding inhibition: minimum distance between distinct
    // streamlines (and non-adjacent samples on the same streamline) to preserve
    // contemplative negative space.
    float minSeparation = 0.075f;

    // Stroke width & calligraphy taper.
    float halfWidth = 0.011f;
    float endpointWidthFraction = 0.18f;
    // Extra domain inset reserved for surface edgeSoftness / filter fringe.
    float domainPadding = 0.016f;

    // CurlNoise parameters.
    float noiseFrequency = 1.65f;
    std::uint32_t noiseOctaves = 3u;
    float curlStrength = 1.0f;
    math::vec2 driftVelocity{0.32f, 0.08f};

    // VortexDipole parameters: if poleCount == 0, seededPoleCount poles are
    // synthesized deterministically from the SeedTree.
    std::uint32_t poleCount = 0u;
    std::uint32_t seededPoleCount = 4u;
    std::array<FlowPole, kMaxFlowPoles> poles{};
};

struct FlowLines {
    std::vector<math2B::SampledPath2D> paths;
    PatternGenerationStats stats;
};

[[nodiscard]] std::expected<FlowLines, PatternGenerationError>
generateFlowLines(const FlowLinesParams& params, const SeedTree& seed,
                  const PatternGenerationLimits& limits = {});

} // namespace mgfx::procedural2B::patterns
