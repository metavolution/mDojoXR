#pragma once

#include "mgfx/procedural2A/SceneCompiler.h"

namespace mgfx::proc2a {
// Independent static Room03x2 recipe; the floor is composed at local y=0.
struct TidalArchiveRecipe {
    Id masterSeed=0x524f4f4d335832ull;
    Quality quality=Quality::High;
    float floorY=0;
};
std::expected<CompiledEnvironment,Error> compileTidalArchive(
    const TidalArchiveRecipe&, const Limits&, const bool* cancelled=nullptr);
} // namespace mgfx::proc2a
