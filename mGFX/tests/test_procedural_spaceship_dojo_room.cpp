//
// mGFX/tests/test_procedural_spaceship_dojo_room.cpp — Invariant test suite for
// the Procedural Spaceship Temple Meditation Zen Dojo & Algebraic Extension Ring.
//

#include "mgfx/procedural/SpaceshipDojoRoom.h"
#include "mgfx/MeshFragmentPolicy.h"
#include "mgfx/scene/AssetValidation.h"

#include <cmath>
#include <iostream>
#include <string>

namespace {

using namespace mgfx;
using namespace mgfx::procedural;

bool expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        return false;
    }
    return true;
}

// T1: Seed Determinism & Variation Sensitivity
bool testSeedDeterminismAndVariation() {
    bool ok = true;
    const auto recipeA1 = makeZenSanctuaryDojoRecipe(0xD010'50AC'E5E2'2026ULL, DojoPerformanceTier::Low, 1.0f);
    const auto recipeA2 = makeZenSanctuaryDojoRecipe(0xD010'50AC'E5E2'2026ULL, DojoPerformanceTier::Low, 1.0f);
    const auto recipeB  = makeZenSanctuaryDojoRecipe(0x9988'7766'5544'3322ULL, DojoPerformanceTier::Low, 1.0f);

    const auto stateA1 = generateSpaceshipDojoRoom(recipeA1);
    const auto stateA2 = generateSpaceshipDojoRoom(recipeA2);
    const auto stateB  = generateSpaceshipDojoRoom(recipeB);

    ok &= expect(stateA1.report.deterministicDigest == stateA2.report.deterministicDigest,
                 "Identical seeds must produce bit-identical deterministic digests");
    ok &= expect(stateA1.report.totalVertices == stateA2.report.totalVertices &&
                 stateA1.report.totalTriangles == stateA2.report.totalTriangles,
                 "Identical seeds must produce identical vertex and triangle counts");
    ok &= expect(stateA1.synthesizedTextures[0].baseColor.rgba == stateA2.synthesizedTextures[0].baseColor.rgba,
                 "Identical seeds must synthesize bit-identical RGBA8 texture buffers");
    ok &= expect(stateA1.report.deterministicDigest != stateB.report.deterministicDigest,
                 "Distinct seeds must produce distinct room digests");
    ok &= expect(stateA1.synthesizedTextures[6].normal.rgba != stateB.synthesizedTextures[6].normal.rgba,
                 "Distinct seeds must synthesize distinct Kare-sansui normal maps");
    return ok;
}

// T2: Strict AssetValidation Across Performance Tiers, Shading Modes & Baking Modes
bool testSceneValidationAcrossTiersAndModes() {
    bool ok = true;
    for (auto tier : {DojoPerformanceTier::Low, DojoPerformanceTier::Medium, DojoPerformanceTier::High}) {
        auto recipe = makeZenSanctuaryDojoRecipe(0x1234'5678'9ABC'DEF0ULL, tier, 1.0f);
        recipe.baseRoom.registerTexturesInEmbeddedStore = false;
        const auto state = generateSpaceshipDojoRoom(recipe);

        const auto val = scene::validateScene(state.scene);
        if (!val.ok) {
            for (const auto& err : val.errors) {
                std::cerr << "  validateScene error: " << err << "\n";
            }
        }
        ok &= expect(val.ok, "validateScene must pass with zero errors on all performance tiers");
        ok &= expect(state.report.textureResolution == textureResolutionForTier(tier),
                     "Texture resolution must match performance tier");
        ok &= expect(state.scene.materials.size() == 12U,
                     "Procedural room must synthesize all 12 material families");

        // Verify per-bay MeshChunk bounds are populated on every mesh
        for (const auto& m : state.scene.meshes) {
            ok &= expect(!m.chunks.empty(), "Every procedural mesh must populate MeshChunk bounds");
            for (const auto& c : m.chunks) {
                ok &= expect(c.bounds.radius > 0.0f && std::isfinite(c.bounds.radius),
                             "Every MeshChunk bounding sphere must have positive finite radius");
            }
        }
    }

    // Also test static mesh baking (bakeInstancesToStaticMesh = true) and LeanBakedUnlit mode
    {
        auto bakedRecipe = makeCrystalOvergrowthRecipe(0xCAFE'BABE'2026'0001ULL, DojoPerformanceTier::Low, 1.0f);
        bakedRecipe.baseRoom.bakeInstancesToStaticMesh       = true;
        bakedRecipe.baseRoom.shadingMode                     = DojoShadingMode::LeanBakedUnlit;
        bakedRecipe.baseRoom.registerTexturesInEmbeddedStore = false;
        const auto bakedState = generateSpaceshipDojoRoom(bakedRecipe);
        const auto val = scene::validateScene(bakedState.scene);
        ok &= expect(val.ok, "Baked static mesh + LeanBakedUnlit room must pass validateScene");
        ok &= expect(bakedState.scene.materials[0].unlit,
                     "LeanBakedUnlit mode must mark materials as unlit");
    }

    return ok;
}

// T3: Prefix-Stable van der Corput Density Monotonicity (rho in [0.0, 2.0])
bool testPrefixStableDensityMonotonicity() {
    bool ok = true;
    std::size_t prevTriangles = 0;
    std::size_t prevInstances = 0;

    for (float rho : {0.15f, 0.50f, 1.00f, 1.65f}) {
        auto recipe = makeZenSanctuaryDojoRecipe(0xD010'50AC'E5E2'2026ULL, DojoPerformanceTier::Medium, rho);
        recipe.baseRoom.registerTexturesInEmbeddedStore = false;
        const auto state = generateSpaceshipDojoRoom(recipe);

        ok &= expect(state.report.totalTriangles >= prevTriangles,
                     "Increasing featureDensity must monotonically preserve or increase total triangles");
        ok &= expect(state.report.totalInstances >= prevInstances,
                     "Increasing featureDensity must monotonically preserve or increase total instances");
        prevTriangles = state.report.totalTriangles;
        prevInstances = state.report.totalInstances;
    }
    return ok;
}

// T4: Keepout Ideal K_keepout Quotient Invariant
bool testKeepoutIdealQuotient() {
    bool ok = true;
    DojoRoomParams baseParams{};
    baseParams.registerTexturesInEmbeddedStore = false;
    auto state = generateBaseDojoRoom(baseParams);

    ok &= expect(state.keepout.evaluateSdf(math::vec3(0.0f, -1.5f, 20.0f)) < 0.0f,
                 "KeepoutIdeal SDF must be negative inside the central player corridor");
    ok &= expect(state.keepout.evaluateSdf(math::vec3(9.5f, -1.5f, 20.0f)) > 0.0f,
                 "KeepoutIdeal SDF must be positive in the lateral zen garden basins");

    // Attempt to place an operator on a custom anchor inside the central keepout corridor
    SubspaceAnchor forbiddenAnchor{};
    forbiddenAnchor.kind       = RoomSubspaceKind::ZenGardenBasin;
    forbiddenAnchor.position   = math::vec3(0.0f, baseParams.floorY, 15.0f); // dead-center in corridor!
    forbiddenAnchor.normal     = math::vec3(0.0f, 1.0f, 0.0f);
    forbiddenAnchor.tangent    = math::vec3(1.0f, 0.0f, 0.0f);
    forbiddenAnchor.generation = 0U;
    forbiddenAnchor.stableId   = 99999ULL;

    ProceduralRoomState testState = state;
    testState.anchors.clear();
    testState.anchors.push_back(forbiddenAnchor);

    RoomExtensionOp op{
        .kind           = ExtensionKind::ZenStoneAndLantern,
        .targetSubspace = RoomSubspaceKind::ZenGardenBasin,
        .symmetry       = {SymmetryGroupKind::Identity, 1, 0.0f, 0.0f},
        .density        = 1.0f,
        .scale          = 1.0f,
    };
    const std::size_t objsBefore = testState.scene.objects.size();
    applyExtensionStage(testState, RoomExtensionStage{{op}});
    ok &= expect(testState.scene.objects.size() == objsBefore &&
                 testState.report.keepoutRejectedCount == 1U,
                 "KeepoutIdeal must quotient out any floor decoration encroaching on the central corridor");
    return ok;
}

// T5: 3-Pass Operator Semiring Laws (+ Parallel vs * Iterative Composition over V^(1)->V^(2)->V^(3))
bool testSemiringIterativeComposition() {
    bool ok = true;
    const auto recipe = makeCrystalOvergrowthRecipe(0xC295'7A10'9988'7766ULL, DojoPerformanceTier::High, 1.2f);
    ok &= expect(recipe.extensions.stages.size() == 3U,
                 "CrystalOvergrowth recipe must form a 3-stage sequential semiring product");

    auto modRecipe = recipe;
    modRecipe.baseRoom.registerTexturesInEmbeddedStore = false;
    const auto state = generateSpaceshipDojoRoom(modRecipe);

    ok &= expect(state.currentGeneration == 3U,
                 "Applying a 3-stage program must advance generation to 3");
    ok &= expect(state.report.spawnedSubspaceAnchors > 0U,
                 "Pass 1 and Pass 2 operators must spawn V^(2) and V^(3) child subspace anchors");

    bool hasGen1 = false;
    bool hasGen2 = false;
    for (const auto& a : state.anchors) {
        if (a.generation == 1U) hasGen1 = true;
        if (a.generation == 2U) hasGen2 = true;
    }
    ok &= expect(hasGen1 && hasGen2,
                 "Iterative semiring composition must populate both Grade-2 (gen=1) and Grade-3 (gen=2) child anchors");
    return ok;
}

// T6: Discrete Symmetry Group Orbit Invariants & Positive Determinant Guarantee
bool testSymmetryGroupOrbits() {
    bool ok = true;
    DojoRoomParams params{};
    params.bayCount = 3U;

    SubspaceAnchor anchor{};
    anchor.position = math::vec3(8.5f, -2.24f, 12.0f);
    anchor.normal   = math::vec3(0.0f, 1.0f, 0.0f);
    anchor.tangent  = math::vec3(1.0f, 0.0f, 0.0f);
    anchor.bayIndex = 1U;

    const auto idOrbit  = evaluateSymmetryOrbit(anchor, {SymmetryGroupKind::Identity, 1, 0.0f, 0.0f}, params);
    const auto bilOrbit = evaluateSymmetryOrbit(anchor, {SymmetryGroupKind::BilateralX, 2, 0.0f, 0.0f}, params);
    const auto cycOrbit = evaluateSymmetryOrbit(anchor, {SymmetryGroupKind::CyclicAroundAnchor, 5, 0.5f, 0.0f}, params);
    const auto dihOrbit = evaluateSymmetryOrbit(anchor, {SymmetryGroupKind::DihedralAroundAnchor, 4, 0.5f, 0.0f}, params);
    const auto latOrbit = evaluateSymmetryOrbit(anchor, {SymmetryGroupKind::BayTranslationLattice, 3, 0.0f, 0.0f}, params);
    const auto gldOrbit = evaluateSymmetryOrbit(anchor, {SymmetryGroupKind::GlideReflectionXZ, 2, 0.0f, 0.0f}, params);

    ok &= expect(idOrbit.size()  == 1U, "Identity group must have orbit size 1");
    ok &= expect(bilOrbit.size() == 2U, "BilateralX group must have orbit size 2 for off-axis anchor");
    ok &= expect(cycOrbit.size() == 5U, "Cyclic C_5 group must have orbit size 5");
    ok &= expect(dihOrbit.size() == 8U, "Dihedral D_4 group must have orbit size 8");
    ok &= expect(latOrbit.size() == 3U, "BayTranslationLattice must match bayCount=3");
    ok &= expect(gldOrbit.size() == 2U, "GlideReflectionXZ must have orbit size 2");

    // Verify BilateralX mirrors X coordinate while keeping det(M_3x3) == +1
    ok &= expect(std::abs(bilOrbit[0][3].x + bilOrbit[1][3].x) < 1e-4f,
                 "BilateralX orbit must mirror X position across X = 0");
    for (const auto& m : dihOrbit) {
        const float det = glm::determinant(math::mat3(m));
        ok &= expect(std::abs(det - 1.0f) < 1e-3f,
                     "All symmetry orbit transforms must lie in SO(3) (det = +1) to prevent inverted normals");
    }
    return ok;
}

// T7: Kare-sansui SDF Wave Equation & Render-Core Stage 3 Policy Verification
bool testKaresansuiWaveAndRenderPolicy() {
    bool ok = true;
    const std::vector<math::vec3> stones = {{0.5f, 0.5f, 0.08f}};
    const float hNear = DojoNoise::evaluateKaresansuiHeight(math::vec2(0.59f, 0.50f), stones);
    const float hFar  = DojoNoise::evaluateKaresansuiHeight(math::vec2(0.05f, 0.05f), stones);
    ok &= expect(std::isfinite(hNear) && std::isfinite(hFar) && std::abs(hNear - hFar) > 1e-4f,
                 "Kare-sansui heightfield must be finite and modulated by stone SDF distance");

    const auto sandNormal = makeZenRakedSandNormalTexture(64U, 0xD010ULL, stones, 0.25f);
    ok &= expect(sandNormal.width == 64U && sandNormal.height == 64U &&
                 sandNormal.rgba.size() == 64U * 64U * 4U,
                 "makeZenRakedSandNormalTexture must produce valid RGBA8 normal buffer");

    // Verify Stage 3 Clustered Studio PBR policy resolution (Decision 5A)
    const auto studioPolicy = resolveMeshFragmentPolicy(false, false, true);
    ok &= expect(studioPolicy.lightingStage == 3U &&
                 studioPolicy.usesClusteredLighting() &&
                 studioPolicy.usesShadowMaps() &&
                 studioPolicy.maySampleOpaqueScene(),
                 "clusteredStudioPbr must select Stage 3 with clustered lights, shadows, and refraction");
    return ok;
}

// T8: Multi-Room Spaceship Temple Complex, Portal Visibility Gating & Spline Traversal
bool testMultiRoomTempleComplexAndPortals() {
    bool ok = true;

    DojoTempleComplexRecipe recipe = makeCanonicalTempleComplexRecipe(
        0xD010'50AC'E5E2'2026ULL, DojoPerformanceTier::Low, 1.0f);
    for (auto& node : recipe.nodes) {
        node.recipe.baseRoom.registerTexturesInEmbeddedStore = false;
    }

    ok &= expect(recipe.nodes.size() == 4U,
                 "Canonical temple complex must have 4 connected room nodes");
    ok &= expect(recipe.portals.size() == 3U,
                 "Canonical temple complex must have 3 connecting portal morphisms");

    ProceduralTempleComplexState complex = generateSpaceshipTempleComplex(recipe);
    ok &= expect(complex.placedRooms.size() == 4U,
                 "Generated complex must contain 4 placed room nodes");
    ok &= expect(complex.mergedState.scene.materials.size() == 12U,
                 "All rooms in the complex must share the 12 synthesized procedural PBR materials");

    // Validate unified multi-room scene
    const auto val = scene::validateScene(complex.mergedState.scene);
    if (!val.ok) {
        for (const auto& err : val.errors) {
            std::cerr << "  [validateScene complex error] " << err << "\n";
        }
    }
    ok &= expect(val.ok, "Multi-room temple complex scene must pass validateScene");

    // Verify longitudinal progression: EntryAirlock -> ZenSanctuaryHall -> Rotunda -> Arboretum
    for (std::size_t i = 0; i + 1U < complex.placedRooms.size(); ++i) {
        ok &= expect(complex.placedRooms[i].worldKeepout.zMax <
                     complex.placedRooms[i + 1U].worldKeepout.zMin,
                     "Adjacent rooms must be ordered along +Z separated by their portal collar");
    }

    // Portal visibility gating checks:
    // 1. Looking forward (+Z) from EntryAirlock along the central spine must see into ZenSanctuaryHall
    const math::vec3 eyeInAirlock(0.0f, 0.0f, 5.0f);
    ok &= expect(isTempleRoomVisibleThroughPortals(
                     complex, 0U, eyeInAirlock, math::vec3(0.0f, 0.0f, 1.0f)),
                 "Camera's current room (EntryAirlock) must always be visible");
    ok &= expect(isTempleRoomVisibleThroughPortals(
                     complex, 1U, eyeInAirlock, math::vec3(0.0f, 0.0f, 1.0f)),
                 "Looking +Z through open portal from EntryAirlock must see ZenSanctuaryHall");

    // 2. Looking sideways (+X) at the EntryAirlock wall must cull downstream rooms
    ok &= expect(!isTempleRoomVisibleThroughPortals(
                     complex, 1U, eyeInAirlock, math::vec3(1.0f, 0.0f, 0.0f)),
                 "Looking +X away from the +Z portal must cull downstream rooms");

    // 3. Sealing Portal 0 (openRatio = 0) must block visibility to downstream rooms even when looking +Z
    ProceduralTempleComplexState sealedComplex = complex;
    sealedComplex.portals[0].openRatio = 0.0f;
    ok &= expect(!isTempleRoomVisibleThroughPortals(
                     sealedComplex, 1U, eyeInAirlock, math::vec3(0.0f, 0.0f, 1.0f)),
                 "Closed bulkhead portal (openRatio=0) must block visibility into adjacent room");

    // 4. Catmull-Rom spline trajectory must span all 4 rooms and remain strictly inside KeepoutIdeal
    const std::vector<math::vec3> spline = sampleTempleComplexCatmullRomTrack(complex, 16);
    ok &= expect(spline.size() >= 32U,
                 "sampleTempleComplexCatmullRomTrack must produce dense multi-room trajectory");
    ok &= expect(findContainingTempleRoomIndex(complex, spline.front()) == 0U &&
                 findContainingTempleRoomIndex(complex, spline.back()) == 3U,
                 "Spline trajectory must start in EntryAirlock (0) and end in BioluminescentArboretum (3)");

    for (const auto& pt : spline) {
        const float sdf = evaluateComplexKeepoutSdf(complex, pt);
        if (!(sdf < 0.0f)) {
            std::cerr << "  [Spline Keepout FAIL] pt=(" << pt.x << "," << pt.y << "," << pt.z
                      << ") sdf=" << sdf << "\n";
            ok = false;
            break;
        }
    }

    // 5. Verify 6-room branching Cruciform Temple Complex (±X lateral transept wings off Node 2 Rotunda)
    DojoTempleComplexRecipe cruciformRecipe = makeCruciformTempleComplexRecipe(
        0xD010'50AC'E5E2'2026ULL, DojoPerformanceTier::Low, 1.0f);
    for (auto& node : cruciformRecipe.nodes) {
        node.recipe.baseRoom.registerTexturesInEmbeddedStore = false;
    }
    ok &= expect(cruciformRecipe.nodes.size() == 6U && cruciformRecipe.portals.size() == 5U,
                 "Cruciform temple complex must have 6 room nodes and 5 portal morphisms");

    ProceduralTempleComplexState cruciform = generateSpaceshipTempleComplex(cruciformRecipe);
    const auto cruciformVal = scene::validateScene(cruciform.mergedState.scene);
    ok &= expect(cruciformVal.ok, "6-room Cruciform temple complex must pass validateScene");

    // Standing at the center of Node 2 (OctagonalMeditationRotunda), looking +X must see
    // Node 4 (StarboardCrystalReliquary) while culling Node 5 (PortZenPavilion at -X).
    const auto& rotunda = cruciform.placedRooms[2];
    const auto& starboardWing = cruciform.placedRooms[4];
    const auto& portWing      = cruciform.placedRooms[5];
    ok &= expect(rotunda.worldKeepout.starboardPortalOpen && rotunda.worldKeepout.portPortalOpen,
                 "OctagonalMeditationRotunda in Cruciform complex must have both Starboard (+X) and Port (-X) lateral portals open");
    ok &= expect(starboardWing.worldKeepout.portPortalOpen && !starboardWing.worldKeepout.starboardPortalOpen,
                 "StarboardCrystalReliquary (+X wing) must have its Port (-X) entry portal open");
    ok &= expect(portWing.worldKeepout.starboardPortalOpen && !portWing.worldKeepout.portPortalOpen,
                 "PortZenPavilion (-X wing) must have its Starboard (+X) entry portal open");
    const math::vec3 eyeInRotunda(
        0.0f,
        rotunda.worldKeepout.floorY + 1.8f,
        0.5f * (rotunda.worldKeepout.zMin + rotunda.worldKeepout.zMax));
    ok &= expect(findContainingTempleRoomIndex(cruciform, eyeInRotunda) == 2U,
                 "Camera in OctagonalMeditationRotunda must resolve to room index 2");
    ok &= expect(isTempleRoomVisibleThroughPortals(
                     cruciform, 4U, eyeInRotunda, math::vec3(1.0f, 0.0f, 0.0f)),
                 "Looking +X in Rotunda must see StarboardCrystalReliquary (Node 4) through lateral portal");
    ok &= expect(!isTempleRoomVisibleThroughPortals(
                     cruciform, 5U, eyeInRotunda, math::vec3(1.0f, 0.0f, 0.0f)),
                 "Looking +X in Rotunda must cull PortZenPavilion (Node 5) behind camera at -X");

    // 6. Verify Cruciform Catmull-Rom spline visits lateral ±X transept wings (Node 4 & Node 5)
    //    and remains strictly inside evaluateComplexKeepoutSdf < 0 across all 6 rooms.
    const std::vector<math::vec3> cruciformSpline = sampleTempleComplexCatmullRomTrack(cruciform, 20);
    bool visitedStarboardWing = false;
    bool visitedPortWing      = false;
    for (const auto& pt : cruciformSpline) {
        const std::size_t rIdx = findContainingTempleRoomIndex(cruciform, pt);
        if (rIdx == 4U) visitedStarboardWing = true;
        if (rIdx == 5U) visitedPortWing      = true;
        if (!(evaluateComplexKeepoutSdf(cruciform, pt) < 0.0f)) {
            std::cerr << "  [Cruciform Spline Keepout FAIL] pt=(" << pt.x << "," << pt.y << "," << pt.z << ")\n";
            ok = false;
            break;
        }
    }
    ok &= expect(visitedStarboardWing && visitedPortWing,
                 "Cruciform Catmull-Rom track must traverse both Starboard (+X) and Port (-X) transept wings");

    // 7. Verify per-room atmospheric mood envelopes & C^1 portal-threshold interpolation
    const pbr::Atmosphere airlockAtmos = evaluateTempleComplexAtmosphere(complex, eyeInAirlock);
    const pbr::Atmosphere portalMidAtmos = evaluateTempleComplexAtmosphere(
        complex, complex.portals[0].portalCenterWorld);
    ok &= expect(std::abs(airlockAtmos.worldRadiance -
                          complex.placedRooms[0].atmosphere.worldRadiance) < 1e-4f,
                 "Deep inside EntryAirlock, complex atmosphere must match EntryAirlock's authored mood");
    const float expectedMidRad = 0.5f * (complex.placedRooms[0].atmosphere.worldRadiance +
                                         complex.placedRooms[1].atmosphere.worldRadiance);
    ok &= expect(std::abs(portalMidAtmos.worldRadiance - expectedMidRad) < 1e-3f,
                 "At portal midpoint, evaluateTempleComplexAtmosphere must blend adjacent room atmospheres 50/50");

    return ok;
}

} // namespace

int main() {
    bool ok = true;
    ok &= testSeedDeterminismAndVariation();
    ok &= testSceneValidationAcrossTiersAndModes();
    ok &= testPrefixStableDensityMonotonicity();
    ok &= testKeepoutIdealQuotient();
    ok &= testSemiringIterativeComposition();
    ok &= testSymmetryGroupOrbits();
    ok &= testKaresansuiWaveAndRenderPolicy();
    ok &= testMultiRoomTempleComplexAndPortals();

    if (!ok) {
        std::cerr << "test_procedural_spaceship_dojo_room FAILED\n";
        return 1;
    }
    std::cout << "test_procedural_spaceship_dojo_room passed all 8 invariant suites!\n";
    return 0;
}
