#pragma once

// Modular Sanctuary & Spaceship-Dojo Architectural Grammar (`ArchitecturalGrammar`)
// for `mgfx::procedural2B::environment`.
//
// Synthesizes coherent structural architecture around an arbitrary gameplay/meditation
// `ISpatialKeepoutField`:
//   - Central *Engawa* timber/stone meditation deck + perimeter curb framing a
//     sunken *Kare-sansui* Zen gravel courtyard moat
//   - Modular side & back colonnade bays (pillars, lintel beams, *Kumiko* backlit
//     *Shoji* screens, and chamfered circuit/mycelium relief panels)
//   - Coffered sanctuary ceiling grid with central skylight oculus
//   - Focal Torii / Cyber-Temple Sanctuary Gate at the altar end (-Z)
//   - Placement anchors for botanical pockets (bonsai pedestals, bamboo groves)
//     and sculptural bounce luminaires!

#include <cstdint>
#include <vector>

#include "mgfx/math/Types.h"
#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/core/SpatialKeepoutField.h"
#include "mgfx/procedural2B/surfaces/LivingMaterialCompiler.h"
#include "mgfx/procedural2B/surfaces/SculpturalLightBaker.h"

namespace mgfx::procedural2B::environment {

struct ArchitecturalMaterialSet {
    scene::MaterialIndex structuralTimberOrMetal = scene::kInvalidIndex;
    scene::MaterialIndex backdropWallPanel       = scene::kInvalidIndex;
    scene::MaterialIndex kumikoScreen            = scene::kInvalidIndex;
    scene::MaterialIndex deckFloor               = scene::kInvalidIndex;
    scene::MaterialIndex stoneCurbAndPlinth      = scene::kInvalidIndex;
    scene::MaterialIndex heroLacquerTorii        = scene::kInvalidIndex;
    surfaces::LivingPhaseBank livingConduitBank{};
    bool hasLivingConduits = false;
};

struct ArchitecturalGrammarParams {
    float floorY = 0.0f;
    float ceilingHeight = 4.6f;

    // Central meditation/dojo deck footprint (surrounded by sunken Zen garden moat):
    float deckHalfWidthX = 4.2f;
    float deckHalfDepthZ = 6.2f;
    float centerZ = -2.0f;
    // Optional inner cutout half-extents (e.g. when `DojoCourtFloorSynthesizer` covers
    // the central combat pad above `engawa_deck`, eliminating 100%-occluded sub-floor):
    math::vec2 deckInnerCutoutHalfExtentXZ{0.0f};

    // Outer sanctuary hall envelope enclosing the sunken garden moat:
    float hallHalfWidthX = 8.4f;
    float hallHalfDepthZ = 10.6f;
    float sunkenGardenDepth = 0.24f;

    std::uint32_t sideBayCount = 5u;
    bool openFrontHangarPortal = false; // true for RetroHangarTempleWorld starfield vista!
    bool emitDeckAndCurbs = true;       // false when a dedicated floor domain (`DojoCourtFloorSynthesizer`) owns the deck & curbs
    bool enclosedSanctuaryDetail = false; // true adds +Z entrance portal bulkhead, skylight oculus, knee-braces, bay lanterns & upper-bay L3 conduits
    bool openSkylightOculus = false;    // true leaves the central 3.60 x 5.20 m skylight oculus open to overhead StarfieldNebula2B!
    float cantedButtressTilt = 0.0f;    // > 0 leans pillars inward (monolithic Sith/spaceship hull)
    float circuitReliefAmount = 0.5f;   // [0..1] amount of 3D extruded L3 circuit/mycelium conduits
};

struct BotanicalPocketAnchor {
    math::vec3 position{0.0f};
    float facingYawRadians = 0.0f;
    float maxRadius = 1.1f;
    bool isHeroPedestal = false;
};

struct ArchitecturalBuildOutput {
    std::vector<surfaces::SculpturalEmitter> emitters;
    std::vector<BotanicalPocketAnchor> botanicalAnchors;
    math::vec2 gardenMinXZ{-8.0f, -12.0f};
    math::vec2 gardenMaxXZ{ 8.0f,   8.0f};
    float gardenBedY = -0.24f;
};

[[nodiscard]] ArchitecturalBuildOutput synthesizeSanctuaryArchitecture(
    SceneCompiler& compiler,
    const ArchitecturalGrammarParams& params,
    const ArchitecturalMaterialSet& materials,
    const surfaces::SculpturalLightRig& baseLightRig,
    const SeedTree& seed,
    const ISpatialKeepoutField* keepout = nullptr);

} // namespace mgfx::procedural2B::environment
