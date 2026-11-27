// Independent L01 room: rooml0202. Original room: room03s2.
#pragma once

#include "mgfx/procedural2A/Garden.h"
#include "mgfx/procedural2A/SceneCompiler.h"
#include "render/procedural/ProceduralDojoRoom.h"
#include "render/procedural2A/RoomL0202Facts.h"

namespace mdojo {
inline constexpr std::string_view kRoomL0202CompositionUri =
    "procedural2a://rooml0202/zen-enclosed-v1";

// Cold, owning output in one authored frame, including the analytic deck.
// This is not an adopted/native scene and must not be reported as one.
struct RoomL0202Composition {
    mgfx::scene::Scene architecture;
    mgfx::proc2a::CompiledEnvironment garden;
    mgfx::scene::Scene floor;
    RoomL0202Facts facts;
    DojoRoomEnvelope envelope;
    procedural::ProceduralDojoSubPartStats architectureStats;
    std::string architectureRecipe;
    std::vector<mgfx::proc2a::GardenSlot> gardenSlots;
};
RoomL0202Composition buildRoomL0202Composition();

using Room03s2Composition = RoomL0202Composition;
inline Room03s2Composition buildRoom03s2Composition() { return buildRoomL0202Composition(); }
} // namespace mdojo
