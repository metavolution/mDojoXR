#pragma once
#include "mgfx/procedural2A/Types.h"
#include "mgfx/scene/Scene.h"
namespace mgfx::proc2a {
struct CompiledEnvironment {
    scene::Scene statics, dynamics;
    std::vector<AnimationChannel> animation;
    Layout layout;
    Report report;
};
std::expected<CompiledEnvironment,Error> compile(const Recipe&, const Limits&, const bool* cancelled=nullptr);
struct GardenSlot;
std::expected<CompiledEnvironment,Error> compileGarden(
    const Recipe&, std::span<const GardenSlot>, const Limits&, const bool* cancelled=nullptr);
} // namespace mgfx::proc2a
