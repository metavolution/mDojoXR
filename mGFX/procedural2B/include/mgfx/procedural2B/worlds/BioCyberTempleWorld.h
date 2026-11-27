#pragma once

// Phase P6.1 — `BioCyberTempleWorld` (`mgfx_proc2B_worlds`).
//
// Continuous Jedi/Shaolin Light Sanctum <-> Sith Obsidian Cyber-Temple generator
// parameterized by `darkSideAlignment` in [0, 1]:
//   - Interpolated `FormLanguageVector` from warm travertine/gold/jade-cyan to
//     canted volcanic obsidian, brushed bronze, and crimson-amber energy conduits
//   - 8-fold D4 mandala `CircuitRouter` floor & sanctuary monolith pillars
//   - Levitating thin-film iridescent Holocron octahedra & caged energy relics
//   - Bio-cyber bonsai / crystalline obelisk sanctuary alcoves

#include <cstdint>
#include <string>

#include "mgfx/core/TaskGraph.h"
#include "mgfx/procedural2B/core/Proc2BTypes.h"
#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/core/SpatialKeepoutField.h"

namespace mgfx::procedural2B::worlds {

struct BioCyberTempleRecipe {
    std::string worldId = "proc2B_biocyber_temple";
    std::uint64_t masterSeed = 0x2BC7BE802026ull;
    PerformanceTier tier = PerformanceTier::Med;
    float featureDensity = 1.0f;
    float darkSideAlignment = 0.0f; // 0.0 = Jedi/Shaolin Light, 1.0 = Sith Obsidian

    float floorY = 0.0f;
    float centerZ = -2.0f;
    float hallHalfWidthX = 10.5f;
    float hallHalfDepthZ = 12.5f;
    float ceilingHeight = 6.8f;
};

[[nodiscard]] CompiledWorld compileBioCyberTempleWorld(
    const BioCyberTempleRecipe& recipe,
    const ISpatialKeepoutField* keepout = nullptr,
    core::TaskGraph* optionalTaskGraph = nullptr);

} // namespace mgfx::procedural2B::worlds
