#pragma once
#include "app/Room04a1Selection.h"
#include "mgfx/procedural2A/ContemplativeRoom.h"
#include "render/DojoFloor.h"

namespace mdojo {
inline mgfx::proc2a::ContemplativeRoomRecipe room04a1Recipe(std::string_view uri) {
    (void)resolveRoom04a1(uri);
    mgfx::proc2a::ContemplativeRoomRecipe recipe;
    recipe.floorY = kDojoDeckY;
    return recipe;
}
inline mgfx::proc2a::Limits room04a1Limits(const mgfx::proc2a::ContemplativeRoomRecipe& recipe) {
    return mgfx::proc2a::limitsFor(recipe.quality);
}
} // namespace mdojo
