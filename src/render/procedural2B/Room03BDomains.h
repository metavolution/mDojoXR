#pragma once

#include <cstdint>
#include <vector>

#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/environment/ArchitecturalGrammar.h"
#include "mgfx/procedural2B/environment/DojoCourtFloorSynthesizer.h"
#include "mgfx/procedural2B/worlds/FormLanguage.h"
#include "render/procedural2B/Room03BRecipe.h"

namespace mgfx::core { class TaskGraph; }

namespace mdojo::procedural2B::detail {

// Cold preparation interfaces. The garden borrows floor layout and architecture
// anchors/light emitters; those outputs must exist before garden synthesis begins.
struct EnclosedArchitectureSynthesisResult {
    mgfx::procedural2B::CompiledWorld world{};
    mgfx::procedural2B::environment::ArchitecturalBuildOutput archOut{};
    mgfx::procedural2B::surfaces::SculpturalLightRig fullRig{};
};

struct FloorSynthesisResult {
    mgfx::procedural2B::CompiledWorld world{};
    mgfx::procedural2B::environment::DojoCourtFloorOutput floorInfo{};
};

[[nodiscard]] mgfx::procedural2B::environment::DojoCourtFloorParams makeFloorParamsFromForm(
    const mgfx::procedural2B::worlds::FormLanguageVector& form,
    bool enclosedSanctuaryHull);

[[nodiscard]] FloorSynthesisResult synthesizeRoom03BFloorDomain(
    std::uint64_t seed,
    const mgfx::procedural2B::ResolvedProc2BBudget& budget,
    const mgfx::procedural2B::environment::DojoCourtFloorParams& params,
    const mgfx::procedural2B::surfaces::SculpturalLightRig& rig,
    mgfx::core::TaskGraph& pool);

[[nodiscard]] EnclosedArchitectureSynthesisResult synthesizeEnclosed6BayArchitectureDomain(
    const Room03BParsedRecipe& parsed,
    const mgfx::procedural2B::worlds::FormLanguageVector& form,
    const mgfx::procedural2B::ResolvedProc2BBudget& archBudget,
    const mgfx::procedural2B::surfaces::SculpturalLightRig& baseRig,
    const mgfx::procedural2B::ISpatialKeepoutField& keepout,
    mgfx::core::TaskGraph& pool);

[[nodiscard]] mgfx::procedural2B::CompiledWorld synthesizeSanctuaryGardenDomain(
    const Room03BParsedRecipe& parsed,
    const mgfx::procedural2B::worlds::FormLanguageVector& form,
    const mgfx::procedural2B::ResolvedProc2BBudget& gardenBudget,
    const mgfx::procedural2B::environment::DojoCourtFloorOutput& floorInfo,
    const std::vector<mgfx::procedural2B::environment::BotanicalPocketAnchor>& botanicalAnchors,
    const mgfx::procedural2B::surfaces::SculpturalLightRig& fullRig,
    const mgfx::procedural2B::ISpatialKeepoutField& keepout,
    bool enclosedSanctuaryHull,
    mgfx::core::TaskGraph& pool);

} // namespace mdojo::procedural2B::detail
