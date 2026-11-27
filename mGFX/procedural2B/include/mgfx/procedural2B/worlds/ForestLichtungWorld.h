#pragma once

// Phase P6.3b — `ForestLichtungWorld` (`mgfx_proc2B_worlds`).
//
// Procedural *Waldlichtung* (Sacred Forest Clearing) 2B World driven by
// `EcologicalFieldSet`:
//   - Organic mossy valley terrain with level central glade & dappled light shafts
//   - Ancient perimeter Space-Colonization canopy trees with fluted root buttresses
//   - Bioluminescent *MyceliumNetwork* anastomosis root veins pulsing across the forest floor
//   - Moss-draped *Iwakura* boulders, golden-angle iridescent blossoms & fern colonies

#include <cstdint>
#include <string>

#include "mgfx/core/TaskGraph.h"
#include "mgfx/procedural2B/core/Proc2BTypes.h"
#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/core/SpatialKeepoutField.h"

namespace mgfx::procedural2B::worlds {

struct ForestLichtungRecipe {
    std::string worldId = "proc2B_forest_lichtung";
    std::uint64_t masterSeed = 0x2BF08E572026ull;
    PerformanceTier tier = PerformanceTier::Med;
    float featureDensity = 1.0f;

    float floorY = 0.0f;
    float centerZ = -2.0f;
    float clearingInnerRadius = 6.2f;
    float domainHalfExtent = 18.0f;
    bool mobileDirectBudget = false;
    bool mobileMediumBudget = false;
    bool allowSelectiveUnlit = true;
};

[[nodiscard]] CompiledWorld compileForestLichtungWorld(
    const ForestLichtungRecipe& recipe,
    const ISpatialKeepoutField* keepout = nullptr,
    core::TaskGraph* optionalTaskGraph = nullptr);

} // namespace mgfx::procedural2B::worlds
