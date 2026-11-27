#pragma once

#include "mgfx/procedural2A/SceneCompiler.h"

namespace mgfx::proc2a {
// Independent Room04a1 composition. The floor top is at floorY; no existing
// room recipe, pattern implementation, or renderer is modified.
struct ContemplativeRoomRecipe {
    Id masterSeed=0x524f4f4d30344131ull;
    Quality quality=Quality::High;
    float floorY=0;
};

// This optional bridge links 2A scene compilation and 2B patterns, not 2B
// surfaces or worlds. All three motif tiles are prepared once on the CPU.
std::expected<CompiledEnvironment,Error> compileContemplativeRoom(
    const ContemplativeRoomRecipe&, const Limits&, const bool* cancelled=nullptr);
} // namespace mgfx::proc2a
