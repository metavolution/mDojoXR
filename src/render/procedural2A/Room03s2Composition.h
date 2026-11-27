#pragma once

#include "mgfx/procedural2A/Garden.h"
#include "mgfx/procedural2A/SceneCompiler.h"
#include "render/procedural/ProceduralDojoRoom.h"
#include "render/procedural2A/Room03s2Facts.h"

namespace mdojo {
inline constexpr std::string_view kRoom03s2CompositionUri =
    "procedural2a://room03s2/zen-enclosed-v1";

// Cold, owning output in one authored frame, including the analytic deck.
// This is not an adopted/native scene and must not be reported as one.
struct Room03s2Composition {
    mgfx::scene::Scene architecture;
    mgfx::proc2a::CompiledEnvironment garden;
    mgfx::scene::Scene floor;
    Room03s2Facts facts;
    DojoRoomEnvelope envelope;
    procedural::ProceduralDojoSubPartStats architectureStats;
    std::string architectureRecipe;
    std::vector<mgfx::proc2a::GardenSlot> gardenSlots;
};
Room03s2Composition buildRoom03s2Composition();
} // namespace mdojo
