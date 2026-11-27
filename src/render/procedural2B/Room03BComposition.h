#pragma once

// Pure-`PROCEDURAL2B` 3-Domain (`architecture` + `garden` + `floor`) `Room03B`
// Sanctuary Composer (`Room03BComposition.h`).
//
// Synthesizes the complete `15 x 21 m` 6-bay enclosed Zen-Botanical / Bio-Cyber
// Dojo Sanctuary (as well as `RetroHangar` and `ForestLichtung` 2B variants
// with grounded `DojoCourtFloorSynthesizer` combat courts) using 100% native
// `mGFX::procedural2B` modules — zero `procedural2A` or legacy Gen-1 imports.

#include <string_view>

#include "mgfx/procedural2B/core/Proc2BTypes.h"
#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/worlds/WorldAestheticScorer.h"
#include "render/DojoSceneProfile.h"
#include "render/procedural2B/Room03BFacts.h"
#include "render/procedural2B/Room03BRecipe.h"
#include "render/procedural2B/Room03BWorldPresets.h"

namespace mdojo::procedural2B {

struct Room03BCompiledComposition {
    Room03BParsedRecipe parsed{};
    mgfx::procedural2B::PerformanceTier tier = mgfx::procedural2B::PerformanceTier::Med;

    mgfx::procedural2B::CompiledWorld architecture{};
    mgfx::procedural2B::CompiledWorld garden{};
    mgfx::procedural2B::CompiledWorld floor{};

    mgfx::procedural2B::worlds::WorldAestheticScore aestheticScore{};
    Room03BFacts facts{};
    std::uint32_t candidatesEvaluated = 1u;
};

// Live presentation always prepares one candidate. Only explicit cold preflight
// may spend the requested search budget and return a pinned winning recipe.
enum class Room03BCompileMode { Runtime, OfflineSearch };

[[nodiscard]] mgfx::procedural2B::PerformanceTier selectRoom03BPerformanceTier(
    const Room03BParsedRecipe& parsed,
    const DojoSceneProfile& profile) noexcept;

[[nodiscard]] Room03BCompiledComposition compileRoom03BComposition(
    std::string_view roomAssetPath,
    const DojoSceneProfile& profile,
    bool allowSelectiveUnlit,
    Room03BCompileMode mode = Room03BCompileMode::Runtime);

} // namespace mdojo::procedural2B
