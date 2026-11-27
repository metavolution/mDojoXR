#include "render/procedural2B/Room03BDomains.h"

#include "mgfx/procedural2B/core/SeedTree.h"
#include "render/DojoFloor.h"

namespace mdojo::procedural2B::detail {

using namespace mgfx::procedural2B;

[[nodiscard]] environment::DojoCourtFloorParams makeFloorParamsFromForm(
    const worlds::FormLanguageVector& form,
    bool enclosedSanctuaryHull) {
    environment::DojoCourtFloorParams fp{};
    fp.uriPrefix = "procedural2B://room03b/floor";
    fp.floorY = kDojoDeckY;
    fp.centerZ = -2.0f;
    fp.courtHalfWidthX = 2.50f;
    fp.courtHalfDepthZ = 5.00f;
    fp.guideWidth = 0.08f;

    if (enclosedSanctuaryHull) {
        // Accepted 15 x 21 m 6-bay enclosed dojo envelope (`Z in [-12.5, +8.5]`):
        fp.engawaHalfWidthX = 4.50f;
        fp.foreDeckHalfDepthZ = 8.60f;
        fp.aftDeckHalfDepthZ = 10.50f;
        fp.hallHalfWidthX = 7.50f;
        fp.hallHalfDepthZ = 10.50f;
        fp.sunkenGardenDepth = 0.24f;
    } else {
        // Compact grounded training court pad for open Hangar / Forest worlds:
        fp.engawaHalfWidthX = 3.95f;
        fp.foreDeckHalfDepthZ = 5.65f;
        fp.aftDeckHalfDepthZ = 5.65f;
        fp.hallHalfWidthX = 4.15f;
        fp.hallHalfDepthZ = 5.65f;
        fp.sunkenGardenDepth = 0.14f;
    }

    fp.includeCenterStanceCross = true;
    fp.includeEngawaAndThresholds = true;
    fp.includeSunkenMoatCurbs = true;

    fp.botanicalOrganic = form.botanicalOrganic;
    fp.cyberCircuitry = form.cyberCircuitry;
    fp.sacredLuminance = form.sacredLuminance;
    fp.weatheredPatina = form.weatheredPatina;

    fp.courtPrimaryLinear = form.timberPrimary * 0.78f;
    fp.courtSecondaryLinear = form.timberDark * 0.92f;
    fp.engawaTimberLinear = form.timberPrimary;
    fp.stoneCurbLinear = form.stonePrimary;
    fp.guideEmissiveLinear = form.emissivePrimary;
    fp.accentEmissiveLinear = form.emissiveSecondary;
    return fp;
}

FloorSynthesisResult synthesizeRoom03BFloorDomain(
    std::uint64_t seed,
    const ResolvedProc2BBudget& budget,
    const environment::DojoCourtFloorParams& params,
    const surfaces::SculpturalLightRig& rig,
    mgfx::core::TaskGraph& pool) {
    FloorSynthesisResult out{};
    SceneCompiler floorCompiler("room03b_floor", seed ^ 0x2BF100802026ull, budget);
    const SeedTree floorSeed(seed ^ 0x2BF100802026ull);
    out.floorInfo = environment::synthesizeDojoCourtFloor(
        floorCompiler, params, rig, floorSeed.child("court_floor"), &pool);
    // The floor is the walkable deck; do not penalize it against the play keepout.
    out.world = floorCompiler.finalize(nullptr);
    return out;
}

} // namespace mdojo::procedural2B::detail
