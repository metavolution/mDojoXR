#pragma once

#include <cstddef>

#include "render/Room01sContent.h"
#include "render/procedural/ProceduralRoomDecorator.h"

namespace mdojo {

// Resolve product presentation policy before either CPU scene is generated.
// Explicit URI options remain subordinate to tier budgets and Room01s lean.
[[nodiscard]] inline procedural::ProceduralPerformanceTier resolveProceduralRoomRuntimePolicy(
    procedural::ProceduralDojoConfig& room,
    procedural::ProceduralRoomDecorationConfig& decorations,
    Room01sContent content, std::size_t styleTextureBudget) {
    using namespace procedural;
    if (isRoom01sLean(content)) {
        room.shadingMode = ProceduralShadingMode::LeanBakedUnlit;
        room.shadingModeOverride = ProceduralShadingMode::LeanBakedUnlit;
        if (room.performanceTier == ProceduralPerformanceTier::Auto) {
            room.performanceTier = ProceduralPerformanceTier::Low;
        }
    }
    auto tier = room.performanceTier;
    if (tier == ProceduralPerformanceTier::Auto) {
        tier = styleTextureBudget <= (8u << 20) ? ProceduralPerformanceTier::Low
             : styleTextureBudget <= (24u << 20) ? ProceduralPerformanceTier::Med
             : ProceduralPerformanceTier::High;
    }
    decorations.seed = room.decorationSeed.value_or(room.seed);
    applyPerformanceTierAndDensity(room, decorations, tier, room.featureDensity, room.themePreset);
    room.hasFloorDeck = false;
    return tier;
}

} // namespace mdojo
