#pragma once

// Phase P5.3 — Golden-Angle Iridescent Lotus, Fern Rosette & Velvet Moss Synthesizer.
//
// Populates *Kare-sansui* boulder islands and sanctuary garden beds with:
//   - Golden-angle Vogel phyllotaxis (`137.507764 deg`) multi-whorl lotus/bell blossoms
//     bound to `HeroIridescent` (`ExtendedPbr` thin-film interference)
//   - Velvet *Koke* moss cushion caps conformed to boulder crests
//   - Arched pinnate Zen fern rosettes (`windSway = true`)

#include <cstdint>
#include <span>

#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/core/SeedTree.h"

namespace mgfx::procedural2B::botany {

struct FloralMossParams {
    float featureDensity = 1.0f;
    std::uint32_t maxBlossomsPerAnchor = 4u;
    std::uint32_t maxFernsPerAnchor = 5u;
    scene::MaterialIndex iridescentBlossomMaterial = scene::kInvalidIndex;
    scene::MaterialIndex mossMaterial = scene::kInvalidIndex;
    scene::MaterialIndex fernMaterial = scene::kInvalidIndex;
};

void synthesizeBoulderMossAndBlossoms(
    SceneCompiler& compiler,
    std::span<const math::vec3> anchorCenters,
    const FloralMossParams& params,
    const SeedTree& seed);

} // namespace mgfx::procedural2B::botany
