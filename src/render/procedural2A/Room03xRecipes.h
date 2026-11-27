#pragma once
#include "app/Room03xSelection.h"
#include "mgfx/procedural2A/EclipseSanctuary.h"
#include "render/DojoFloor.h"

namespace mdojo {
inline mgfx::proc2a::EclipseSanctuaryRecipe room03xRecipe(std::string_view uri) {
    (void)resolveRoom03x(uri);
    mgfx::proc2a::EclipseSanctuaryRecipe recipe;
    // Keep the reusable generator local, but compile the product's complete
    // placement into the hashed geometry so floor/target grounding agree.
    recipe.floorY = kDojoDeckY;
    return recipe;
}
inline mgfx::proc2a::Limits room03xLimits(const mgfx::proc2a::EclipseSanctuaryRecipe& recipe) {
    return mgfx::proc2a::limitsFor(recipe.quality);
}
} // namespace mdojo
