#pragma once

// Phase P6.2b — `RetroHangarTempleWorld` (`mgfx_proc2B_worlds`).
//
// Retro-futuristic Spaceship Hangar-Temple Sanctuary combining:
//   - Cathedral-scale brushed-titanium & chamfered PCB bulkhead hangar bays
//   - Open magnetic-containment hangar portal (`openFrontHangarPortal = true`)
//     overlooking the live procedural galactic starfield & nebula filaments
//   - Recessed *Kare-sansui* Zen rock & bonsai meditation alcoves flanking the flight deck

#include <cstdint>
#include <string>

#include "mgfx/core/TaskGraph.h"
#include "mgfx/procedural2B/core/Proc2BTypes.h"
#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/core/SpatialKeepoutField.h"

namespace mgfx::procedural2B::worlds {

struct RetroHangarTempleRecipe {
    std::string worldId = "proc2B_retro_hangar";
    std::uint64_t masterSeed = 0x2B4A96A82026ull;
    PerformanceTier tier = PerformanceTier::Med;
    float featureDensity = 1.0f;

    float floorY = 0.0f;
    float centerZ = -2.0f;
    float hallHalfWidthX = 11.8f;
    float hallHalfDepthZ = 14.0f;
    float ceilingHeight = 7.4f;
    bool mobileDirectBudget = false;
    bool mobileMediumBudget = false;
    bool allowSelectiveUnlit = true;
    math::vec2 deckInnerCutoutHalfExtentXZ{0.0f};
};

[[nodiscard]] CompiledWorld compileRetroHangarTempleWorld(
    const RetroHangarTempleRecipe& recipe,
    const ISpatialKeepoutField* keepout = nullptr,
    core::TaskGraph* optionalTaskGraph = nullptr);

} // namespace mgfx::procedural2B::worlds
