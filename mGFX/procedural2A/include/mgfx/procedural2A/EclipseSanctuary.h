#pragma once

#include "mgfx/procedural2A/SceneCompiler.h"

namespace mgfx::proc2a {
// Independent Room03x scene: no changes to the frozen Room03a recipe.
struct EclipseSanctuaryRecipe {
    Id masterSeed=0x524f4f4d303358ull;
    Quality quality=Quality::High;
    // World-space elevation of the deck top; geometry is composed locally.
    float floorY=0;
};
std::expected<CompiledEnvironment,Error> compileEclipseSanctuary(
    const EclipseSanctuaryRecipe&, const Limits&, const bool* cancelled=nullptr);
} // namespace mgfx::proc2a
