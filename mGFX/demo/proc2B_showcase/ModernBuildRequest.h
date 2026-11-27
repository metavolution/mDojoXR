#pragma once

// Host scheduling equivalence, not a replacement for compiled content identity.
// Compare explicit values rather than struct bytes (which contain padding) or
// approximate floats (which can silently merge distinct procedural recipes).
#include <bit>
#include <cstdint>
#include <tuple>

#include "mgfx/procedural2B/worlds/CompositionPipeline.h"

namespace mgfx::proc2b_showcase {

[[nodiscard]] inline bool sameModernBuildRequest(
    const procedural2B::worlds::WorldIntent& a, procedural2B::PerformanceTier aTier,
    const procedural2B::worlds::WorldIntent& b, procedural2B::PerformanceTier bTier) noexcept {
    if (aTier != bTier) return false;
    const auto key = [](const procedural2B::worlds::WorldIntent& intent) noexcept {
        // Structured binding deliberately requires updating this comparison if
        // WorldIntent gains fields, instead of silently ignoring new controls.
        const auto& [seed, preset, density, botany, circuitry, floorY, centerZ,
                     starfield, openPortal, warmth, curvature, symmetry, patina,
                     emission, morphology, realization] = intent;
        return std::tuple{seed, preset,
            std::bit_cast<std::uint32_t>(density), std::bit_cast<std::uint32_t>(botany),
            std::bit_cast<std::uint32_t>(circuitry), std::bit_cast<std::uint32_t>(floorY),
            std::bit_cast<std::uint32_t>(centerZ), starfield, openPortal,
            std::bit_cast<std::uint32_t>(warmth), std::bit_cast<std::uint32_t>(curvature),
            std::bit_cast<std::uint32_t>(symmetry), std::bit_cast<std::uint32_t>(patina),
            std::bit_cast<std::uint32_t>(emission), morphology, realization};
    };
    return key(a) == key(b);
}

} // namespace mgfx::proc2b_showcase
