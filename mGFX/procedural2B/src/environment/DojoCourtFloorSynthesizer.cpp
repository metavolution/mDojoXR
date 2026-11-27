#include "mgfx/procedural2B/environment/DojoCourtFloorSynthesizer.h"

#include <algorithm>
#include <cmath>

#include "mgfx/procedural2B/geometry/InstancingPacker.h"
#include "mgfx/procedural2B/geometry/ReliefExtruder.h"
#include "mgfx/procedural2B/patterns/CircuitRouter.h"
#include "mgfx/procedural2B/patterns/HoneycombVoronoi.h"
#include "mgfx/procedural2B/patterns/MyceliumNetwork.h"
#include "mgfx/procedural2B/patterns/ReactionDiffusion.h"
#include "mgfx/procedural2B/surfaces/PatternTextureBaker.h"

namespace mgfx::procedural2B::environment {

namespace {

void appendFloorRect(scene::MeshData& dst,
                     const char* label,
                     float minX,
                     float maxX,
                     float minZ,
                     float maxZ,
                     float elevationY,
                     std::uint32_t subdivX,
                     std::uint32_t subdivZ,
                     float uvPerMeter) {
    if (maxX - minX <= 1.0e-4f || maxZ - minZ <= 1.0e-4f) {
        return;
    }
    const float midX = 0.5f * (minX + maxX);
    const float midZ = 0.5f * (minZ + maxZ);
    const float halfX = 0.5f * (maxX - minX);
    const float halfZ = 0.5f * (maxZ - minZ);

    // `axisU = (+halfX, 0, 0)` x `axisV = (0, 0, -halfZ)` -> exact `(0, +1, 0)` normal.
    auto panel = geometry::buildSubdividedPanel(
        label,
        {midX, elevationY, midZ},
        {halfX, 0.0f, 0.0f},
        {0.0f, 0.0f, -halfZ},
        std::max(1u, subdivX),
        std::max(1u, subdivZ),
        {std::max(0.15f, (maxX - minX) * uvPerMeter),
         std::max(0.15f, (maxZ - minZ) * uvPerMeter)});
    geometry::appendMeshTransformed(dst, panel);
}

surfaces::SurfaceFieldEvaluator makeCourtTatamiHexEvaluator(
    const patterns::CellularPatternField& kikkoField,
    const math::vec3& primaryLinear,
    const math::vec3& secondaryLinear,
    const math::vec3& glowLinear,
    float circuitAccent) {
    return [kikkoField, primaryLinear, secondaryLinear, glowLinear, circuitAccent](
               const math::vec2& uv) -> surfaces::SurfaceTexelSample {
        // Map [0, 1]^2 seamlessly into [-1, 1]^2 domain of `kikkoField`:
        const math::vec2 p = uv * 2.0f - math::vec2(1.0f);
        const auto cell = kikkoField.evaluateSdf2D(p);

        const float ribBand = std::clamp(1.0f - std::abs(cell.ribSignedDistance) / 0.020f, 0.0f, 1.0f);
        const float groove = (cell.ribSignedDistance < 0.0f) ? 1.0f : 0.0f;

        // Subtle woven fiber micro-striation modulated per hexagonal cell:
        const float angle = (cell.cellId % 3u) * 1.04719755f;
        const math::vec2 dir{std::cos(angle), std::sin(angle)};
        const float weave = 0.5f + 0.5f * std::sin(glm::dot(uv, dir) * 188.49556f);

        math::vec3 albedo = glm::mix(secondaryLinear, primaryLinear,
                                     0.30f + 0.45f * cell.cellRandom01 + 0.25f * weave);
        albedo = glm::mix(albedo, secondaryLinear * 0.65f, groove * 0.72f);

        // Delicate linear `.a` emissive trace along a subset of cellular nodes:
        const float activeCell = (cell.cellRandom01 > (1.0f - 0.28f * circuitAccent)) ? 1.0f : 0.0f;
        const float emissiveMask = std::clamp(ribBand * activeCell * (0.20f + 0.55f * circuitAccent), 0.0f, 1.0f);
        if (emissiveMask > 0.01f) {
            albedo = glm::mix(albedo, glowLinear * 0.35f, emissiveMask * 0.35f);
        }

        surfaces::SurfaceTexelSample sample{};
        sample.linearAlbedo = albedo;
        sample.emissiveMask = emissiveMask;
        sample.height = (1.0f - groove) * 0.38f + weave * 0.08f;
        sample.roughness = std::clamp(0.46f + 0.20f * weave - 0.10f * groove, 0.18f, 0.88f);
        sample.metallic = 0.04f + 0.14f * groove * circuitAccent;
        sample.ao = 1.0f - 0.28f * groove;
        return sample;
    };
}

surfaces::SurfaceFieldEvaluator makeStanceGuideEvaluator(
    const math::vec3& trimDarkLinear,
    const math::vec3& guideGlowLinear) {
    return [trimDarkLinear, guideGlowLinear](
               const math::vec2& uv) -> surfaces::SurfaceTexelSample {
        // Crisp brushed-metal bezel framing a high-precision linear `.a` luminous core:
        const float edgeDistU = std::min(uv.x, 1.0f - uv.x);
        const float centerBand = std::clamp((edgeDistU - 0.14f) / 0.18f, 0.0f, 1.0f);
        const float tickPulse = 0.84f + 0.16f * std::cos(uv.y * 62.831853f);
        const float emissive = std::clamp(centerBand * tickPulse, 0.0f, 1.0f);

        surfaces::SurfaceTexelSample sample{};
        sample.linearAlbedo = glm::mix(trimDarkLinear, guideGlowLinear * 0.55f, centerBand * 0.75f);
        sample.emissiveMask = 0.22f + 0.78f * emissive;
        sample.height = 0.25f + 0.35f * centerBand;
        sample.roughness = glm::mix(0.32f, 0.18f, centerBand);
        sample.metallic = glm::mix(0.65f, 0.15f, centerBand);
        sample.ao = 0.92f + 0.08f * centerBand;
        return sample;
    };
}

} // namespace

DojoCourtFloorOutput synthesizeDojoCourtFloor(
    SceneCompiler& compiler,
    const DojoCourtFloorParams& params,
    const surfaces::SculpturalLightRig& lightRig,
    const SeedTree& seed,
    core::TaskGraph* optionalTaskGraph) {
    DojoCourtFloorOutput out{};
    const auto& budget = compiler.budget();
    const PerformanceTier tier = budget.tier;

    const float deckY = params.floorY;
    const float moatDepth = std::max(0.08f, params.sunkenGardenDepth);
    const float gardenY = deckY - moatDepth;
    out.gardenBedY = gardenY;

    const float cz = params.centerZ;
    const float cx = std::max(1.20f, params.courtHalfWidthX);
    const float czHalf = std::max(2.00f, params.courtHalfDepthZ);
    const float gw = std::clamp(params.guideWidth, 0.03f, 0.22f);
    const float hgw = 0.5f * gw;
    const float ix = std::max(hgw + 0.20f, cx - gw);
    const float iz = std::max(hgw + 0.20f, czHalf - gw);

    const float ex = std::max(cx + 0.45f, params.engawaHalfWidthX);
    const float foreHZ = std::clamp(params.foreDeckHalfDepthZ, czHalf, params.hallHalfDepthZ);
    const float aftHZ = std::clamp(params.aftDeckHalfDepthZ, czHalf, params.hallHalfDepthZ);
    const float hallHX = std::max(ex + 0.50f, params.hallHalfWidthX);
    const float hallHZ = std::max(aftHZ, params.hallHalfDepthZ);
    const float curbW = 0.18f;

    // Record exact flanking & fore sunken garden basin bounds for downstream garden synthesis:
    const float aftGardenStopZ = cz + std::min(foreHZ, hallHZ - 1.85f);
    out.leftBasinMinXZ  = {-hallHX + curbW, cz - hallHZ + curbW};
    out.leftBasinMaxXZ  = {-ex - curbW,     aftGardenStopZ};
    out.rightBasinMinXZ = { ex + curbW,     cz - hallHZ + curbW};
    out.rightBasinMaxXZ = { hallHX - curbW, aftGardenStopZ};
    out.foreBasinMinXZ  = {-ex - curbW,     cz - hallHZ + curbW};
    out.foreBasinMaxXZ  = { ex + curbW,     cz - foreHZ - curbW};

    // 1. Bake L0 Toksvig-filtered PBR + Linear-`.a` Emissive Floor Texture Sets:
    surfaces::TextureBakeParams bakeParams{};
    bakeParams.width = budget.baseTileResolution;
    bakeParams.height = budget.baseTileResolution;
    bakeParams.bakeNormalAndOrm = true;

    patterns::HoneycombVoronoiParams kikkoParams{};
    kikkoParams.mode = patterns::CellularPatternMode::KumikoKikko;
    kikkoParams.hexRadius = 0.26f;
    kikkoParams.ribHalfWidth = 0.013f;
    const auto kikkoField = patterns::generateHoneycombVoronoi(
        kikkoParams, seed.child("court_kikko"));

    const auto courtTexSet = surfaces::bakeProceduralTextureSet(
        makeCourtTatamiHexEvaluator(
            kikkoField,
            params.courtPrimaryLinear,
            params.courtSecondaryLinear,
            params.guideEmissiveLinear,
            params.cyberCircuitry),
        bakeParams,
        optionalTaskGraph);
    const auto courtTex = surfaces::registerBakedTextures(
        compiler, params.uriPrefix + "/court_kikko", courtTexSet);

    surfaces::TextureBakeParams guideBake = bakeParams;
    guideBake.width = std::max(128u, budget.baseTileResolution / 2u);
    guideBake.height = std::max(128u, budget.baseTileResolution / 2u);
    guideBake.bakeNormalAndOrm = !budget.selectiveUnlitArchitecture;
    const auto guideTexSet = surfaces::bakeProceduralTextureSet(
        makeStanceGuideEvaluator(params.courtSecondaryLinear * 0.75f, params.guideEmissiveLinear),
        guideBake,
        optionalTaskGraph);
    const auto guideTex = surfaces::registerBakedTextures(
        compiler, params.uriPrefix + "/stance_guide", guideTexSet);

    surfaces::RegisteredTextureIndices engawaTex{};
    if (params.includeEngawaAndThresholds) {
        patterns::CircuitRouterParams engawaCircuitParams{};
        engawaCircuitParams.symmetry = patterns::CircuitSymmetryMode::BilateralX;
        engawaCircuitParams.busBundleCount =
            static_cast<std::uint32_t>(std::lround(3.0f + 4.0f * params.cyberCircuitry));
        engawaCircuitParams.lanesPerBundle = 2u;
        engawaCircuitParams.activeFraction = std::clamp(0.25f + 0.55f * params.cyberCircuitry, 0.15f, 1.0f);
        const auto engawaCircuit = patterns::generateCircuitPattern(
            engawaCircuitParams, seed.child("engawa_circuit"));

        patterns::MyceliumNetworkParams engawaMycParams{};
        engawaMycParams.sporeRootCount = 3u;
        engawaMycParams.initialTipsPerSpore = 4u;
        engawaMycParams.maxSteps = 34u;
        engawaMycParams.activeFraction = std::clamp(0.25f + 0.50f * params.botanicalOrganic, 0.15f, 1.0f);
        const auto engawaMycelium = patterns::generateMyceliumNetwork(
            engawaMycParams, seed.child("engawa_mycelium"));

        const auto engawaTexSet = surfaces::bakeProceduralTextureSet(
            surfaces::makeTimberWithInlayEvaluator(
                params.engawaTimberLinear,
                params.courtSecondaryLinear,
                glm::mix(params.accentEmissiveLinear, params.guideEmissiveLinear, params.cyberCircuitry),
                seed.child("engawa_timber"),
                (params.cyberCircuitry >= params.botanicalOrganic) ? &engawaCircuit : &engawaMycelium,
                {-1.0f, -1.0f},
                { 1.0f,  1.0f},
                0.44f),
            bakeParams,
            optionalTaskGraph);
        engawaTex = surfaces::registerBakedTextures(
            compiler, params.uriPrefix + "/engawa_walkway", engawaTexSet);
    }

    surfaces::RegisteredTextureIndices curbTex{};
    if (params.includeSunkenMoatCurbs) {
        patterns::ReactionDiffusionParams curbRdParams{};
        curbRdParams.preset = patterns::GrayScottPreset::Lichen;
        curbRdParams.width = budget.reactionDiffusionGridSize;
        curbRdParams.height = budget.reactionDiffusionGridSize;
        curbRdParams.steps = budget.reactionDiffusionSteps;
        const auto curbLichen = patterns::solveReactionDiffusion(
            curbRdParams, seed.child("curb_lichen"), optionalTaskGraph);

        const auto curbTexSet = surfaces::bakeProceduralTextureSet(
            surfaces::makeStonePatinaEvaluator(
                params.stoneCurbLinear,
                glm::mix(math::vec3(0.22f, 0.36f, 0.20f),
                         params.guideEmissiveLinear * 0.40f,
                         params.cyberCircuitry * 0.40f),
                seed.child("curb_stone"),
                params.weatheredPatina > 0.12f ? &curbLichen : nullptr),
            bakeParams,
            optionalTaskGraph);
        curbTex = surfaces::registerBakedTextures(
            compiler, params.uriPrefix + "/moat_curb_stone", curbTexSet);
    }

    // 2. Compile 3-Class Semantic Floor Materials:
    {
        SemanticMaterialSpec courtSpec{};
        courtSpec.name = "dojo_court_kikko_mat";
        courtSpec.role = SemanticMaterialRole::PrimaryDielectric;
        courtSpec.baseColorTex = courtTex.baseColorTex;
        courtSpec.normalTex = courtTex.normalTex;
        courtSpec.metallicRoughnessTex = courtTex.ormTex;
        courtSpec.occlusionTex = courtTex.ormTex;
        courtSpec.roughnessFactor = 0.50f;
        courtSpec.emissiveFactor = params.guideEmissiveLinear;
        courtSpec.emissiveStrength = 0.28f + 0.35f * params.cyberCircuitry;
        out.courtMatMaterial = compiler.addSemanticMaterial(courtSpec);
    }
    {
        SemanticMaterialSpec guideSpec{};
        guideSpec.name = "dojo_court_stance_guides";
        guideSpec.role = SemanticMaterialRole::ArchitecturalBackdrop;
        guideSpec.baseColorTex = guideTex.baseColorTex;
        guideSpec.normalTex = guideTex.normalTex;
        guideSpec.metallicRoughnessTex = guideTex.ormTex;
        guideSpec.occlusionTex = guideTex.ormTex;
        guideSpec.roughnessFactor = 0.24f;
        guideSpec.emissiveFactor = params.guideEmissiveLinear;
        guideSpec.emissiveStrength = 1.15f + 0.55f * params.sacredLuminance;
        out.stanceGuideMaterial = compiler.addSemanticMaterial(guideSpec);
    }
    if (params.includeEngawaAndThresholds) {
        SemanticMaterialSpec engawaSpec{};
        engawaSpec.name = "dojo_engawa_walkway";
        engawaSpec.role = SemanticMaterialRole::PrimaryDielectric;
        engawaSpec.baseColorTex = engawaTex.baseColorTex;
        engawaSpec.normalTex = engawaTex.normalTex;
        engawaSpec.metallicRoughnessTex = engawaTex.ormTex;
        engawaSpec.occlusionTex = engawaTex.ormTex;
        engawaSpec.roughnessFactor = 0.44f;
        engawaSpec.emissiveFactor =
            glm::mix(params.accentEmissiveLinear, params.guideEmissiveLinear, params.cyberCircuitry);
        engawaSpec.emissiveStrength = 0.30f + 0.35f * params.cyberCircuitry;
        out.engawaWalkwayMaterial = compiler.addSemanticMaterial(engawaSpec);
    }
    if (params.includeSunkenMoatCurbs) {
        SemanticMaterialSpec curbSpec{};
        curbSpec.name = "dojo_moat_stone_curb";
        curbSpec.role = SemanticMaterialRole::PrimaryDielectric;
        curbSpec.baseColorTex = curbTex.baseColorTex;
        curbSpec.normalTex = curbTex.normalTex;
        curbSpec.metallicRoughnessTex = curbTex.ormTex;
        curbSpec.occlusionTex = curbTex.ormTex;
        curbSpec.roughnessFactor = 0.82f;
        out.stoneCurbMaterial = compiler.addSemanticMaterial(curbSpec);
    }

    // 3. Emit Conforming Zero-Z-Fight Inner Combat Court + Metric Stance Guides:
    {
        const std::uint32_t quadSubX = compiler.budget().highTessellation() ? 6u : 4u;
        const std::uint32_t quadSubZ = compiler.budget().highTessellation() ? 10u : 6u;

        scene::MeshData courtBatch{};
        courtBatch.name = "dojo_combat_court_mat";
        if (params.includeCenterStanceCross) {
            // 4 exact disjoint court quadrants surrounding the central stance cross:
            appendFloorRect(courtBatch, "court_q_nw", -ix,  -hgw, cz - iz, cz - hgw, deckY, quadSubX, quadSubZ, 0.85f);
            appendFloorRect(courtBatch, "court_q_ne",  hgw,  ix,  cz - iz, cz - hgw, deckY, quadSubX, quadSubZ, 0.85f);
            appendFloorRect(courtBatch, "court_q_sw", -ix,  -hgw, cz + hgw, cz + iz, deckY, quadSubX, quadSubZ, 0.85f);
            appendFloorRect(courtBatch, "court_q_se",  hgw,  ix,  cz + hgw, cz + iz, deckY, quadSubX, quadSubZ, 0.85f);
        } else {
            appendFloorRect(courtBatch, "court_center", -ix, ix, cz - iz, cz + iz, deckY, quadSubX * 2u, quadSubZ * 2u, 0.85f);
        }

        surfaces::bakeSculpturalVertexLighting(
            courtBatch, lightRig, tier, SemanticMaterialRole::PrimaryDielectric);
        const auto courtMeshIdx = compiler.addMesh(std::move(courtBatch));
        compiler.addObject("dojo_court_mat", courtMeshIdx, out.courtMatMaterial, math::mat4(1.0f), false);

        // Inlaid metric combat boundary ring + optional center orientation cross (zero overlap!):
        scene::MeshData guideBatch{};
        guideBatch.name = "dojo_stance_guide_inlays";

        // Outer 2.5 x 5.0 m court boundary frame (4 exact disjoint strips):
        appendFloorRect(guideBatch, "guide_front", -cx,  cx, cz - czHalf, cz - iz,     deckY, 8u, 1u, 1.0f);
        appendFloorRect(guideBatch, "guide_rear",  -cx,  cx, cz + iz,     cz + czHalf, deckY, 8u, 1u, 1.0f);
        appendFloorRect(guideBatch, "guide_left",  -cx, -ix, cz - iz,     cz + iz,     deckY, 1u, 12u, 1.0f);
        appendFloorRect(guideBatch, "guide_right",  ix,  cx, cz - iz,     cz + iz,     deckY, 1u, 12u, 1.0f);

        if (params.includeCenterStanceCross) {
            // Longitudinal spine + left/right transverse stance arms:
            appendFloorRect(guideBatch, "guide_spine_z", -hgw, hgw, cz - iz,  cz + iz,  deckY, 1u, 12u, 1.0f);
            appendFloorRect(guideBatch, "guide_arm_w",   -ix, -hgw, cz - hgw, cz + hgw, deckY, 4u, 1u,  1.0f);
            appendFloorRect(guideBatch, "guide_arm_e",    hgw, ix,  cz - hgw, cz + hgw, deckY, 4u, 1u,  1.0f);
        }

        surfaces::bakeSculpturalVertexLighting(
            guideBatch, lightRig, tier, SemanticMaterialRole::ArchitecturalBackdrop);
        const auto guideMeshIdx = compiler.addMesh(std::move(guideBatch));
        compiler.addObject("dojo_court_guides", guideMeshIdx, out.stanceGuideMaterial, math::mat4(1.0f), false);
    }

    // 4. Emit Surrounding *Engawa* Timber/Basalt Walkway & Fore/Aft Sanctuary Thresholds:
    if (params.includeEngawaAndThresholds) {
        const std::uint32_t walkSub = compiler.budget().highTessellation() ? 8u : 5u;
        scene::MeshData engawaBatch{};
        engawaBatch.name = "dojo_engawa_and_thresholds";

        // Left & right Engawa walkways flanking the combat court:
        appendFloorRect(engawaBatch, "engawa_left",  -ex, -cx, cz - czHalf, cz + czHalf, deckY, 3u, walkSub * 2u, 0.65f);
        appendFloorRect(engawaBatch, "engawa_right",  cx,  ex, cz - czHalf, cz + czHalf, deckY, 3u, walkSub * 2u, 0.65f);

        // Fore (-Z) shrine approach deck between combat court and altar moat:
        if (foreHZ > czHalf + 0.05f) {
            appendFloorRect(engawaBatch, "engawa_fore_approach", -ex, ex, cz - foreHZ, cz - czHalf, deckY, walkSub, 4u, 0.65f);
        }

        // Aft (+Z) sanctuary entrance promenade:
        //   - Central walkway from `cz + czHalf` to `aftGardenStopZ`
        //   - Full-width entrance threshold from `aftGardenStopZ` flush to `+Z` rear bulkhead (`cz + hallHZ`)
        if (aftGardenStopZ > cz + czHalf + 0.05f) {
            appendFloorRect(engawaBatch, "engawa_aft_mid", -ex, ex, cz + czHalf, aftGardenStopZ, deckY, walkSub, 3u, 0.65f);
        }
        const float fullThresholdStartZ = std::max(cz + czHalf, aftGardenStopZ);
        if (cz + hallHZ > fullThresholdStartZ + 0.05f) {
            appendFloorRect(engawaBatch, "entrance_full_threshold",
                            -hallHX, hallHX, fullThresholdStartZ, cz + hallHZ,
                            deckY, walkSub * 2u, 3u, 0.65f);
        }

        surfaces::bakeSculpturalVertexLighting(
            engawaBatch, lightRig, tier, SemanticMaterialRole::PrimaryDielectric);
        const auto engawaIdx = compiler.addMesh(std::move(engawaBatch));
        compiler.addObject("dojo_engawa_deck", engawaIdx, out.engawaWalkwayMaterial, math::mat4(1.0f), false);
    }

    // 5. Emit Stone Moat Curbs Stepping Cleanly Down into the Sunken *Kare-sansui* Garden Basins:
    if (params.includeSunkenMoatCurbs) {
        scene::MeshData curbBatch{};
        curbBatch.name = "dojo_moat_stone_curbs";

        const float curbHalfH = 0.5f * moatDepth + 0.015f;
        const float curbCenterY = gardenY + curbHalfH - 0.015f;
        const float halfCurbW = 0.5f * curbW;
        const float sideSpanHalfZ = 0.5f * (aftGardenStopZ - (cz - foreHZ));
        const float sideMidZ = 0.5f * (aftGardenStopZ + (cz - foreHZ));

        if (sideSpanHalfZ > 0.10f) {
            // Inner Engawa stone curbs along X = +-ex:
            geometry::appendMeshTransformed(
                curbBatch,
                geometry::buildArchitecturalBox(
                    "moat_curb_inner_left",
                    {halfCurbW, curbHalfH, sideSpanHalfZ + halfCurbW},
                    {-ex - halfCurbW, curbCenterY, sideMidZ},
                    0.65f));
            geometry::appendMeshTransformed(
                curbBatch,
                geometry::buildArchitecturalBox(
                    "moat_curb_inner_right",
                    {halfCurbW, curbHalfH, sideSpanHalfZ + halfCurbW},
                    { ex + halfCurbW, curbCenterY, sideMidZ},
                    0.65f));
        }

        // Fore (-Z) altar moat curb along Z = cz - foreHZ:
        geometry::appendMeshTransformed(
            curbBatch,
            geometry::buildArchitecturalBox(
                "moat_curb_fore",
                {ex + curbW, curbHalfH, halfCurbW},
                {0.0f, curbCenterY, cz - foreHZ - halfCurbW},
                0.65f));

        // Aft (+Z) garden pocket closure curbs along Z = aftGardenStopZ:
        const float pocketHalfSpanX = 0.5f * (hallHX - ex);
        if (pocketHalfSpanX > 0.15f && cz + hallHZ > aftGardenStopZ + 0.05f) {
            const float pocketMidX = 0.5f * (ex + hallHX);
            geometry::appendMeshTransformed(
                curbBatch,
                geometry::buildArchitecturalBox(
                    "moat_curb_aft_left",
                    {pocketHalfSpanX, curbHalfH, halfCurbW},
                    {-pocketMidX, curbCenterY, aftGardenStopZ - halfCurbW},
                    0.65f));
            geometry::appendMeshTransformed(
                curbBatch,
                geometry::buildArchitecturalBox(
                    "moat_curb_aft_right",
                    {pocketHalfSpanX, curbHalfH, halfCurbW},
                    { pocketMidX, curbCenterY, aftGardenStopZ - halfCurbW},
                    0.65f));
        }

        surfaces::bakeSculpturalVertexLighting(
            curbBatch, lightRig, tier, SemanticMaterialRole::PrimaryDielectric);
        const auto curbIdx = compiler.addMesh(std::move(curbBatch));
        compiler.addObject("dojo_moat_curbs", curbIdx, out.stoneCurbMaterial);
    }

    return out;
}

CompiledWorld compileDojoCourtFloorDomain(
    const std::string& worldId,
    std::uint64_t masterSeed,
    const ResolvedProc2BBudget& budget,
    const DojoCourtFloorParams& params,
    const surfaces::SculpturalLightRig& lightRig,
    const ISpatialKeepoutField* keepout,
    core::TaskGraph* optionalTaskGraph) {
    SceneCompiler compiler(worldId, masterSeed, budget);
    const SeedTree floorSeed(masterSeed);
    (void)synthesizeDojoCourtFloor(
        compiler, params, lightRig, floorSeed.child("dojo_court_floor"), optionalTaskGraph);
    return compiler.finalize(keepout);
}

} // namespace mgfx::procedural2B::environment
