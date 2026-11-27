#pragma once
#include "app/Room03x2Selection.h"
#include "mgfx/procedural2A/TidalArchive.h"
#include "render/DojoFloor.h"

namespace mdojo {
inline mgfx::proc2a::TidalArchiveRecipe room03x2Recipe(std::string_view uri) {
    (void)resolveRoom03x2(uri);
    mgfx::proc2a::TidalArchiveRecipe recipe;
    recipe.floorY = kDojoDeckY;
    return recipe;
}
inline mgfx::proc2a::Limits room03x2Limits(const mgfx::proc2a::TidalArchiveRecipe& recipe) {
    return mgfx::proc2a::limitsFor(recipe.quality);
}
} // namespace mdojo
