#pragma once

// Conforming Zero-Z-Fight Dojo Combat & Meditation Court Floor Synthesizer
// (`DojoCourtFloorSynthesizer`) for `mgfx::procedural2B::environment`.
//
// Synthesizes a non-overlapping, edge-conforming multi-zone training and
// meditation sanctuary floor anchored at `floorY` and `centerZ`:
//   1. Inner Combat & Meditation Court (`[-courtHalfWidthX, +courtHalfWidthX]`
//      by `[centerZ - courtHalfDepthZ, centerZ + courtHalfDepthZ]`) partitioned
//      around inlaid metric boundary & center-cross stance guides (`guideWidth`)
//      with zero coplanar overlap (zero Z-fighting at grazing VR angles).
//   2. Surrounding *Engawa* Hinoki/Basalt Perimeter Walkway & Fore/Aft Sanctuary
//      Thresholds connecting the `+Z` entrance portal to the `-Z` altar shrine.
//   3. Stone Moat Curbs stepping down to `floorY - sunkenGardenDepth` to frame
//      flanking sunken *Kare-sansui* Zen garden pockets.
//   4. Procedural L0 Toksvig-filtered PBR + linear-`.a` emissive textures
//      (*Kumiko-Kikko* cellular court weave, 45-deg sacred circuit traces, and
//      Gray-Scott weathered stone curb patina) + sculptural vertex-baked GI/AO.

#include <cstdint>
#include <string>

#include "mgfx/core/TaskGraph.h"
#include "mgfx/math/Types.h"
#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/surfaces/SculpturalLightBaker.h"

namespace mgfx::procedural2B::environment {

struct DojoCourtFloorParams {
    std::string uriPrefix = "procedural2B://court/floor";

    // Spatial envelope (defaults match accepted 15 x 21 m 6-bay dojo court):
    float floorY = 0.0f;
    float centerZ = -2.0f;
    float courtHalfWidthX = 2.50f;   // 5.0 m wide metric combat court
    float courtHalfDepthZ = 5.00f;   // 10.0 m deep metric combat court
    float guideWidth = 0.08f;        // 8 cm inlaid stance boundary & cross guides

    float engawaHalfWidthX = 4.50f;  // 9.0 m wide raised central deck + Engawa
    float foreDeckHalfDepthZ = 8.60f;// extends toward -Z Torii altar moat
    float aftDeckHalfDepthZ = 10.50f;// extends flush to +Z entrance bulkhead
    float hallHalfWidthX = 7.50f;    // outer 15.0 m hall half-width
    float hallHalfDepthZ = 10.50f;   // outer 21.0 m hall half-depth
    float sunkenGardenDepth = 0.24f; // vertical drop into flanking Zen basins

    bool includeCenterStanceCross = true;
    bool includeEngawaAndThresholds = true;
    bool includeSunkenMoatCurbs = true;

    // Aesthetic & form-language material controls:
    float botanicalOrganic = 0.85f;
    float cyberCircuitry = 0.35f;
    float sacredLuminance = 0.70f;
    float weatheredPatina = 0.55f;

    math::vec3 courtPrimaryLinear{0.24f, 0.17f, 0.11f};
    math::vec3 courtSecondaryLinear{0.11f, 0.08f, 0.05f};
    math::vec3 engawaTimberLinear{0.34f, 0.22f, 0.13f};
    math::vec3 stoneCurbLinear{0.23f, 0.24f, 0.26f};
    math::vec3 guideEmissiveLinear{0.24f, 0.92f, 0.80f};
    math::vec3 accentEmissiveLinear{1.00f, 0.74f, 0.36f};
};

struct DojoCourtFloorOutput {
    scene::MaterialIndex courtMatMaterial = scene::kInvalidIndex;
    scene::MaterialIndex stanceGuideMaterial = scene::kInvalidIndex;
    scene::MaterialIndex engawaWalkwayMaterial = scene::kInvalidIndex;
    scene::MaterialIndex stoneCurbMaterial = scene::kInvalidIndex;

    // ExactXZ bounds of the left, right, and fore (-Z) sunken garden basins:
    math::vec2 leftBasinMinXZ{-7.32f, -12.32f};
    math::vec2 leftBasinMaxXZ{-4.68f,   6.60f};
    math::vec2 rightBasinMinXZ{ 4.68f, -12.32f};
    math::vec2 rightBasinMaxXZ{ 7.32f,   6.60f};
    math::vec2 foreBasinMinXZ{-4.68f, -12.32f};
    math::vec2 foreBasinMaxXZ{ 4.68f, -10.78f};
    float gardenBedY = -0.24f;
};

[[nodiscard]] DojoCourtFloorOutput synthesizeDojoCourtFloor(
    SceneCompiler& compiler,
    const DojoCourtFloorParams& params,
    const surfaces::SculpturalLightRig& lightRig,
    const SeedTree& seed,
    core::TaskGraph* optionalTaskGraph = nullptr);

// Convenience wrapper compiling a standalone `CompiledWorld` floor domain slice.
[[nodiscard]] CompiledWorld compileDojoCourtFloorDomain(
    const std::string& worldId,
    std::uint64_t masterSeed,
    const ResolvedProc2BBudget& budget,
    const DojoCourtFloorParams& params,
    const surfaces::SculpturalLightRig& lightRig,
    const ISpatialKeepoutField* keepout = nullptr,
    core::TaskGraph* optionalTaskGraph = nullptr);

} // namespace mgfx::procedural2B::environment
