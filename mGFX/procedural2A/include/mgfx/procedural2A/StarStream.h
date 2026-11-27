#pragma once

#include "mgfx/procedural2A/SceneCompiler.h"
#include "mgfx/procedural2A/StarStreamMotion.h"

namespace mgfx::proc2a {
struct StarStreamRecipe {
    Id masterSeed=0;
    std::uint32_t starsPerLayer=starStreamStarsPerLayer;
    float centerY=0;
};
// Internal cold-path generator; failures are reported through Failure, as with
// the other geometry primitives. Copies are owned by the presentation layer.
std::array<scene::Scene,starStreamLayerCount> generateStarStream(const StarStreamRecipe&,WorkBudget&);
} // namespace mgfx::proc2a
