#pragma once

// Phase P5.2 — Segmented Bamboo Grove Synthesizer (`mgfx_proc2B_botany`).
//
// Synthesizes graceful Zen bamboo (*Take*) groves across perimeter garden pockets:
//   - Gently arching Bishop-frame culms with raised nodal rings (`bambooInternodeLength`)
//   - Multi-blade lanceolate leaf sprays instanced from upper culm nodes (`windSway = true`)
//   - Strict prefix-stable `densityRank` culm & spray activation across `featureDensity`

#include <cstdint>
#include <span>

#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/core/SeedTree.h"

namespace mgfx::procedural2B::botany {

struct BambooGroveParams {
    float culmHeight = 4.2f;
    float pocketRadius = 0.68f;
    std::uint32_t maxCulmsPerPocket = 7u;
    float featureDensity = 1.0f;
    scene::MaterialIndex culmMaterial = scene::kInvalidIndex;
    scene::MaterialIndex leafMaterial = scene::kInvalidIndex;
};

void synthesizeBambooGroves(
    SceneCompiler& compiler,
    std::span<const math::vec3> pocketCenters,
    const BambooGroveParams& params,
    const SeedTree& seed);

} // namespace mgfx::procedural2B::botany
