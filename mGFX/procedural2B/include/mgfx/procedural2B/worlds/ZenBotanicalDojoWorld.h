#pragma once

// Botanical Zen Dojo / Spaceship Meditation Sanctuary World Recipe
// (`ZenBotanicalDojoWorld`) for `mgfx::procedural2B::worlds`.
//
// Lives inside `mGFX` (`mgfx_proc2B_worlds`) parameterized by an abstract
// `ISpatialKeepoutField`, so both standalone `mGFX` demos (`proc2B_showcase`)
// and `mDojoXR` (`Room03B` / `procedural2B://room03b`) can synthesize complete
// Zen Botanical Dojo worlds without coupling `mGFX` to `mDojoXR`.

#include <cstdint>
#include <string>

#include "mgfx/core/TaskGraph.h"
#include "mgfx/procedural2B/core/Proc2BTypes.h"
#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/core/SpatialKeepoutField.h"
#include "mgfx/procedural2B/worlds/FormLanguage.h"

namespace mgfx::procedural2B::worlds {

struct ZenBotanicalDojoRecipe {
    std::string worldId = "zen_botanical_dojo";
    std::uint64_t masterSeed = 0x2B00D0102026ull;
    PerformanceTier tier = PerformanceTier::Med;
    float featureDensity = 1.0f;

    // Vertical anchor of the central *Engawa* meditation/combat deck:
    float floorY = 0.0f;
    float centerZ = -2.0f;
    float deckHalfWidthX = 4.2f;
    float deckHalfDepthZ = 6.2f;
    float hallHalfWidthX = 8.4f;
    float hallHalfDepthZ = 10.6f;
    float ceilingHeight = 4.6f;

    // Optional Room03B 6-bay Spaceship-Dojo Sanctuary extensions (default false so existing
    // unit-test SHA-256 receipts remain bit-identical unless opted in):
    bool enclosedSixBaySanctuary = false;
    bool useConformingCourtFloor = false;
    bool openSkylightOculus = false;
    bool openFrontPortal = false;
    bool includeSkylightStarfield = false;

    FormLanguageVector form = presets::zenBotanicalDojo();
};

[[nodiscard]] CompiledWorld compileZenBotanicalDojoWorld(
    const ZenBotanicalDojoRecipe& recipe,
    const ISpatialKeepoutField* keepout = nullptr,
    core::TaskGraph* optionalTaskGraph = nullptr);

} // namespace mgfx::procedural2B::worlds
