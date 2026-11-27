#pragma once
#include "mgfx/procedural2A/StarStream.h"

namespace mgfx::proc2a {
struct Starfield01Recipe {
    Id masterSeed=0x524f4f4d30345831ull;
    Quality quality=Quality::High;
    float floorY=0;
};
struct Starfield01Environment {
    CompiledEnvironment hull;
    std::array<scene::Scene,starStreamLayerCount> starLayers;
};
std::expected<Starfield01Environment,Error> compileStarfield01(
    const Starfield01Recipe&,const Limits&,const bool* cancelled=nullptr);
} // namespace mgfx::proc2a
