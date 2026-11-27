#pragma once

// Phase P5.1 — Hero Gnarled Bonsai Synthesizer (`mgfx_proc2B_botany`).
//
// Synthesizes multi-organ Zen bonsai specimens combining:
//   - Asymmetric cloud-pad Space Colonization crown + Murray's Law branch taper
//   - Fluted gnarled trunk & Bishop-frame swept surface-creeping *Nebari* roots
//   - Layered flattened pine/juniper cloud foliage pads (`windSway = true`)
//   - Prefix-stable golden-angle accent blossoms on upper crown tips

#include <cstdint>
#include <string>

#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/core/SeedTree.h"

namespace mgfx::procedural2B::botany {

struct BonsaiSynthesisMaterials {
    scene::MaterialIndex barkMaterial = scene::kInvalidIndex;
    scene::MaterialIndex foliageMaterial = scene::kInvalidIndex;
    scene::MaterialIndex blossomMaterial = scene::kInvalidIndex;
};

struct BonsaiParams {
    float height = 1.55f;
    float crownRadius = 1.15f;
    float featureDensity = 1.0f;
    float windsweptLean = 0.22f;
    std::uint32_t maxNebariRoots = 6u;
    bool includeAccentBlossoms = true;
};

void synthesizeHeroBonsai(
    SceneCompiler& compiler,
    const std::string& namePrefix,
    const math::vec3& basePosition,
    float facingYawRadians,
    const BonsaiParams& params,
    const BonsaiSynthesisMaterials& materials,
    const SeedTree& seed);

} // namespace mgfx::procedural2B::botany
