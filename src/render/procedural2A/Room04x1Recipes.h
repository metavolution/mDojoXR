#pragma once
#include "app/Room04x1Selection.h"
#include "mgfx/procedural2A/Starfield01.h"
#include "render/DojoFloor.h"

namespace mdojo {
inline mgfx::proc2a::Starfield01Recipe room04x1Recipe(std::string_view uri) {
    (void)resolveRoom04x1(uri);
    mgfx::proc2a::Starfield01Recipe recipe;
    recipe.floorY = kDojoDeckY;
    return recipe;
}
inline mgfx::proc2a::Limits room04x1Limits(const mgfx::proc2a::Starfield01Recipe& recipe) {
    return mgfx::proc2a::limitsFor(recipe.quality);
}
} // namespace mdojo
