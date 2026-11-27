#include "render/procedural2B/Room03BDomains.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/procedural2B/Proc2BConfig.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/geometry/InstancingPacker.h"
#include "mgfx/procedural2B/geometry/ReliefExtruder.h"
#include "mgfx/procedural2B/geometry/TubeSweeper.h"
#include "mgfx/procedural2B/patterns/MyceliumNetwork.h"
#include "mgfx/procedural2B/patterns/ReactionDiffusion.h"
#include "mgfx/procedural2B/patterns/SpaceColonization.h"
#include "mgfx/procedural2B/patterns/ZenSandField.h"
#include "mgfx/procedural2B/surfaces/LivingMaterialCompiler.h"
#include "mgfx/procedural2B/surfaces/PatternTextureBaker.h"
#include "render/DojoFloor.h"

#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
#if __has_include("mgfx/procedural2B/botany/BonsaiSynthesizer.h")
#define MDOJO_ROOM03B_HAS_BOTANY 1
#include "mgfx/procedural2B/botany/BambooSynthesizer.h"
#include "mgfx/procedural2B/botany/BonsaiSynthesizer.h"
#include "mgfx/procedural2B/botany/FloralMossSynthesizer.h"
#endif
#endif

namespace mdojo::procedural2B::detail {

using namespace mgfx::procedural2B;

[[nodiscard]] CompiledWorld synthesizeSanctuaryGardenDomain(
    const Room03BParsedRecipe& parsed,
    const worlds::FormLanguageVector& form,
    const ResolvedProc2BBudget& gardenBudget,
    const environment::DojoCourtFloorOutput& floorInfo,
    const std::vector<environment::BotanicalPocketAnchor>& botanicalAnchors,
    const surfaces::SculpturalLightRig& fullRig,
    const ISpatialKeepoutField& keepout,
    bool enclosedSanctuaryHull,
    mgfx::core::TaskGraph& pool) {
    const SeedTree rootSeed(parsed.seed ^ 0x2B6A8DE903B0ull);
    ResolvedProc2BBudget compilerBudget = gardenBudget;
    if (!gardenBudget.highTessellation()) {
        compilerBudget.splineRadialSegmentsPrimary =
            std::min(compilerBudget.splineRadialSegmentsPrimary, 7u);
        compilerBudget.maxSpaceColonizationAttractors =
            std::min(compilerBudget.maxSpaceColonizationAttractors, 120u);
    }
    SceneCompiler compiler("room03b_garden", parsed.seed, compilerBudget);
    const float rho = gardenBudget.clampedDensity;
    const float gardenY = floorInfo.gardenBedY;

    // 1. Bake Bark & Weathered *Iwakura* Boulder Patina Textures:
    surfaces::TextureBakeParams tileBake{};
    tileBake.width = gardenBudget.baseTileResolution;
    tileBake.height = gardenBudget.baseTileResolution;
    tileBake.bakeNormalAndOrm = true;

    patterns::ReactionDiffusionParams lichenParams{};
    lichenParams.preset = patterns::GrayScottPreset::Lichen;
    lichenParams.width = gardenBudget.reactionDiffusionGridSize;
    lichenParams.height = gardenBudget.reactionDiffusionGridSize;
    lichenParams.steps = gardenBudget.reactionDiffusionSteps;
    const auto lichenField = patterns::solveReactionDiffusion(
        lichenParams, rootSeed.child("tex/boulder_lichen"), &pool);

    const auto stoneTexSet = surfaces::bakeProceduralTextureSet(
        surfaces::makeStonePatinaEvaluator(
            form.stonePrimary,
            glm::mix(mgfx::math::vec3(0.24f, 0.40f, 0.22f),
                     form.emissivePrimary * 0.42f,
                     form.cyberCircuitry * 0.30f),
            rootSeed.child("tex/boulder_stone"),
            form.weatheredPatina > 0.12f ? &lichenField : nullptr),
        tileBake, &pool);
    const auto stoneTex = surfaces::registerBakedTextures(
        compiler, "procedural2B://room03b/garden/iwakura_stone", stoneTexSet);

    surfaces::RegisteredTextureIndices barkTex{};
    if (form.botanicalOrganic > 0.08f) {
        const auto barkTexSet = surfaces::bakeProceduralTextureSet(
            surfaces::makeBotanicalSurfaceEvaluator(
                {0.34f, 0.23f, 0.15f},
                {0.14f, 0.09f, 0.06f},
                rootSeed.child("tex/bonsai_bark"),
                /*isFissuredBark=*/true),
            tileBake, &pool);
        barkTex = surfaces::registerBakedTextures(
            compiler, "procedural2B://room03b/garden/bonsai_bark", barkTexSet);
    }

    SemanticMaterialSpec stoneMatSpec{};
    stoneMatSpec.name = "room03b_iwakura_boulder_stone";
    stoneMatSpec.role = SemanticMaterialRole::PrimaryDielectric;
    stoneMatSpec.baseColorTex = stoneTex.baseColorTex;
    stoneMatSpec.normalTex = stoneTex.normalTex;
    stoneMatSpec.metallicRoughnessTex = stoneTex.ormTex;
    stoneMatSpec.occlusionTex = stoneTex.ormTex;
    stoneMatSpec.roughnessFactor = 0.85f;
    const auto stoneMat = compiler.addSemanticMaterial(stoneMatSpec);

    // 2. Prefix-Stable *Iwakura* Boulder Islands & Non-Overlapping *Kare-sansui* Gravel Basins:
    struct PlacedBoulder {
        mgfx::math::vec3 pos{0.0f};
        mgfx::math::vec3 radii{0.4f};
        float yaw = 0.0f;
        std::uint32_t protoIdx = 0u;
    };
    std::vector<PlacedBoulder> placedBoulders;
    std::vector<patterns::ZenStoneFootprint> boulderFootprints;

    {
        SeedStream rockRng = rootSeed.child("boulders/rng").stream();
        const SeedTree rockRank = rootSeed.child("boulders/rank");
        const float activeFrac = std::clamp(rho / 1.55f, 0.30f, 1.0f);
        const std::uint32_t maxBoulders = enclosedSanctuaryHull ? 16u : 10u;

        for (std::uint32_t i = 0; i < maxBoulders; ++i) {
            mgfx::math::vec2 xz{};
            if (enclosedSanctuaryHull) {
                const int zone = static_cast<int>(i % 3u);
                if (zone == 0) {
                    xz = {
                        rockRng.range(floorInfo.leftBasinMinXZ.x + 0.55f, floorInfo.leftBasinMaxXZ.x - 0.55f),
                        rockRng.range(floorInfo.leftBasinMinXZ.y + 0.90f, floorInfo.leftBasinMaxXZ.y - 0.90f),
                    };
                } else if (zone == 1) {
                    xz = {
                        rockRng.range(floorInfo.rightBasinMinXZ.x + 0.55f, floorInfo.rightBasinMaxXZ.x - 0.55f),
                        rockRng.range(floorInfo.rightBasinMinXZ.y + 0.90f, floorInfo.rightBasinMaxXZ.y - 0.90f),
                    };
                } else {
                    xz = {
                        rockRng.range(floorInfo.foreBasinMinXZ.x + 0.70f, floorInfo.foreBasinMaxXZ.x - 0.70f),
                        rockRng.range(floorInfo.foreBasinMinXZ.y + 0.45f, floorInfo.foreBasinMaxXZ.y - 0.45f),
                    };
                }
            } else {
                // Perimeter ring outside the compact training pad for Hangar / Forest variants:
                const float angle = (static_cast<float>(i) / static_cast<float>(maxBoulders)) * 6.2831853f +
                                    rockRng.range(-0.18f, 0.18f);
                const float dist = rockRng.range(5.4f, 7.2f);
                xz = {std::cos(angle) * dist, -2.0f + std::sin(angle) * (dist + 1.2f)};
            }

            const mgfx::math::vec3 radii{
                rockRng.range(0.32f, 0.58f),
                rockRng.range(0.24f, 0.46f),
                rockRng.range(0.28f, 0.52f),
            };
            const float yaw = rockRng.range(0.0f, 6.2831853f);

            if (rockRank.densityRank(i) > activeFrac) continue;
            if (keepout.signedClearance({xz.x, kDojoDeckY, xz.y}) < radii.x + 0.30f) continue;

            boulderFootprints.push_back(patterns::ZenStoneFootprint{
                .center = xz,
                .radii = {radii.x * 1.08f, radii.z * 1.08f},
                .rotationRadians = yaw,
                .apronMoundHeight = 0.042f,
            });
            placedBoulders.push_back(PlacedBoulder{
                .pos = {xz.x, gardenY, xz.y},
                .radii = radii,
                .yaw = yaw,
                .protoIdx = i % 3u,
            });
        }

        if (enclosedSanctuaryHull) {
            patterns::ZenSandFieldParams sandParams{};
            sandParams.rakeStyle = patterns::ZenRakeStyle::MeanderingStream;
            sandParams.rakeDirection = {0.0f, 1.0f};
            sandParams.grooveWavelength = 0.19f;
            sandParams.grooveAmplitude = 0.018f;
            sandParams.stones = boulderFootprints;
            const patterns::ZenSandField sandField(sandParams, rootSeed.child("sand_field"));

            SemanticMaterialSpec sandMatSpec{};
            sandMatSpec.name = "room03b_karesansui_gravel";
            sandMatSpec.role = SemanticMaterialRole::ArchitecturalBackdrop;
            sandMatSpec.baseColorFactor = {form.sandTint.x, form.sandTint.y, form.sandTint.z, 1.0f};
            sandMatSpec.roughnessFactor = 0.86f;
            const auto sandMat = compiler.addSemanticMaterial(sandMatSpec);

            const std::uint32_t subX = gardenBudget.highTessellation() ? 24u : 14u;
            const std::uint32_t subZ = gardenBudget.highTessellation() ? 84u : 52u;

            mgfx::scene::MeshData sandBatch{};
            sandBatch.name = "room03b_karesansui_basins";
            geometry::appendMeshTransformed(
                sandBatch,
                geometry::buildZenSandBasinMesh(
                    "sand_basin_left", sandField,
                    floorInfo.leftBasinMinXZ, floorInfo.leftBasinMaxXZ,
                    subX, subZ, gardenY, 0.65f));
            geometry::appendMeshTransformed(
                sandBatch,
                geometry::buildZenSandBasinMesh(
                    "sand_basin_right", sandField,
                    floorInfo.rightBasinMinXZ, floorInfo.rightBasinMaxXZ,
                    subX, subZ, gardenY, 0.65f));
            if (floorInfo.foreBasinMaxXZ.y > floorInfo.foreBasinMinXZ.y + 0.25f) {
                geometry::appendMeshTransformed(
                    sandBatch,
                    geometry::buildZenSandBasinMesh(
                        "sand_basin_fore_altar", sandField,
                        floorInfo.foreBasinMinXZ, floorInfo.foreBasinMaxXZ,
                        subX * 2u, 14u, gardenY, 0.65f));
            }

            surfaces::bakeSculpturalVertexLighting(
                sandBatch, fullRig, gardenBudget.tier, SemanticMaterialRole::ArchitecturalBackdrop);
            const auto sandIdx = compiler.addMesh(std::move(sandBatch));
            compiler.addObject("karesansui_sand_basins", sandIdx, sandMat, mgfx::math::mat4(1.0f), false);
        }

        // Instanced sculpted *Iwakura* boulder archetypes:
        mgfx::scene::MeshIndex boulderProtos[3]{
            mgfx::scene::kInvalidIndex, mgfx::scene::kInvalidIndex, mgfx::scene::kInvalidIndex};
        const std::uint32_t bLat = gardenBudget.highTessellation() ? 16u : 10u;
        const std::uint32_t bLon = gardenBudget.highTessellation() ? 22u : 14u;
        for (std::uint32_t p = 0; p < 3u; ++p) {
            auto bm = geometry::buildZenBoulderMesh(
                "room03b_iwakura_proto_" + std::to_string(p),
                {1.0f, 1.0f, 1.0f}, bLat, bLon,
                rootSeed.child("boulders/proto_" + std::to_string(p)));
            boulderProtos[p] = compiler.addMesh(std::move(bm), /*partitionIntoChunks=*/false);
        }

        geometry::SpatialInstancePacker rockPackers[3];
        for (const auto& rb : placedBoulders) {
            mgfx::math::mat4 xf = glm::translate(mgfx::math::mat4(1.0f), rb.pos);
            xf = glm::rotate(xf, rb.yaw, mgfx::math::vec3(0.0f, 1.0f, 0.0f));
            xf = glm::scale(xf, rb.radii);
            rockPackers[rb.protoIdx].addInstance(xf);
        }
        for (std::uint32_t p = 0; p < 3u; ++p) {
            (void)rockPackers[p].emitIntoCompiler(
                compiler, "room03b_iwakura_boulders_" + std::to_string(p),
                boulderProtos[p], stoneMat, 14.0f);
        }
    }

    // 3. Botanical Specimens (Bay-Aligned Hero Bonsai, Bamboo Groves, Iridescent Lotus & Moss):
    if (form.botanicalOrganic > 0.08f) {
        SemanticMaterialSpec barkMatSpec{};
        barkMatSpec.name = "room03b_bonsai_bark";
        barkMatSpec.role = SemanticMaterialRole::PrimaryDielectric;
        barkMatSpec.baseColorTex = barkTex.baseColorTex;
        barkMatSpec.normalTex = barkTex.normalTex;
        barkMatSpec.metallicRoughnessTex = barkTex.ormTex;
        barkMatSpec.occlusionTex = barkTex.ormTex;
        barkMatSpec.roughnessFactor = 0.84f;
        const auto barkMat = compiler.addSemanticMaterial(barkMatSpec);

        SemanticMaterialSpec blossomMatSpec{};
        blossomMatSpec.name = "room03b_hero_iridescent_blossom";
        blossomMatSpec.role = SemanticMaterialRole::HeroIridescent;
        blossomMatSpec.baseColorFactor = {0.93f, 0.75f, 0.87f, 1.0f};
        blossomMatSpec.roughnessFactor = 0.26f;
        blossomMatSpec.iridescenceFactor = 0.90f;
        blossomMatSpec.iridescenceIor = 1.34f;
        blossomMatSpec.iridescenceThicknessMin = 160.0f;
        blossomMatSpec.iridescenceThicknessMax = 440.0f;
        blossomMatSpec.emissiveFactor = form.emissivePrimary * 0.45f + mgfx::math::vec3(0.35f, 0.15f, 0.25f);
        blossomMatSpec.emissiveStrength = 0.36f;
        blossomMatSpec.doubleSided = true;
        const auto blossomMat = compiler.addSemanticMaterial(blossomMatSpec);

#if defined(MDOJO_ROOM03B_HAS_BOTANY)
        botany::BonsaiSynthesisMaterials bonsaiMats{
            .barkMaterial = barkMat,
            .foliageMaterial = compiler.addSemanticMaterial(SemanticMaterialSpec{
                .name = "room03b_bonsai_pine_foliage",
                .role = SemanticMaterialRole::PrimaryDielectric,
                .baseColorFactor = {0.16f, 0.38f, 0.20f, 1.0f},
                .roughnessFactor = 0.68f,
                .sheenColorFactor = {0.22f, 0.45f, 0.25f},
                .sheenRoughnessFactor = 0.55f,
            }),
            .blossomMaterial = blossomMat,
        };

        std::uint32_t heroIdx = 0u;
        std::vector<mgfx::math::vec3> bambooPockets;
        for (const auto& anchor : botanicalAnchors) {
            if (keepout.signedClearance(anchor.position) < 0.45f) continue;
            if (anchor.isHeroPedestal) {
                botany::BonsaiParams bp{};
                bp.height = 1.58f;
                bp.crownRadius = anchor.maxRadius * 0.92f;
                bp.featureDensity = rho * form.botanicalOrganic;
                botany::synthesizeHeroBonsai(
                    compiler,
                    "room03b_hero_bonsai_" + std::to_string(heroIdx),
                    anchor.position,
                    anchor.facingYawRadians,
                    bp,
                    bonsaiMats,
                    rootSeed.child("botany/bonsai_" + std::to_string(heroIdx)));
                ++heroIdx;
            } else {
                bambooPockets.push_back(anchor.position);
            }
        }

        if (!bambooPockets.empty()) {
            botany::BambooGroveParams groveParams{};
            groveParams.culmHeight = 3.85f;
            groveParams.featureDensity = rho * form.botanicalOrganic;
            botany::synthesizeBambooGroves(
                compiler,
                bambooPockets,
                groveParams,
                rootSeed.child("botany/bamboo_groves"));
        }

        std::vector<mgfx::math::vec3> lotusCenters;
        for (const auto& rb : placedBoulders) {
            lotusCenters.push_back(rb.pos + mgfx::math::vec3(0.0f, rb.radii.y * 0.52f, 0.0f));
        }
        if (!lotusCenters.empty()) {
            botany::FloralMossParams fmParams{};
            fmParams.featureDensity = rho * form.botanicalOrganic;
            fmParams.iridescentBlossomMaterial = blossomMat;
            botany::synthesizeBoulderMossAndBlossoms(
                compiler,
                lotusCenters,
                fmParams,
                rootSeed.child("botany/floral_moss"));
        }
#else
        // Kconfig fallback when `MGFX_PROC2B_BOTANY=OFF`: SpaceColonization bonsai silhouettes!
        patterns::SpaceColonizationParams sc{};
        sc.attractorMin = {-0.85f, 0.35f, -0.85f};
        sc.attractorMax = { 0.85f, 1.55f,  0.85f};
        sc.maxAttractors = gardenBudget.maxSpaceColonizationAttractors;
        sc.activeFraction = std::clamp(0.45f + 0.45f * rho, 0.25f, 1.0f);
        sc.tipRadius = 0.011f;
        sc.maxRootRadius = 0.14f;
        const auto bonsaiGraph = patterns::generateSpaceColonization(
            sc, rootSeed.child("botany_fallback/bonsai"));

        geometry::TubeSweepParams sweep{};
        sweep.name = "room03b_fallback_bonsai";
        sweep.radialSegments = gardenBudget.splineRadialSegmentsPrimary;
        sweep.rootFlareScale = 0.38f;
        sweep.fluteLobeCount = 5u;
        sweep.fluteAmplitude = 0.22f;
        const auto bonsaiMeshIdx = compiler.addMesh(geometry::sweepPatternGraph(bonsaiGraph, sweep));

        auto padOrb = geometry::buildZenBoulderMesh(
            "room03b_fallback_pad", {0.36f, 0.16f, 0.34f}, 8u, 12u,
            rootSeed.child("botany_fallback/pad"));
        const auto padIdx = compiler.addMesh(std::move(padOrb), false);

        geometry::SpatialInstancePacker trunkPacker;
        geometry::SpatialInstancePacker padPacker;
        for (const auto& anchor : botanicalAnchors) {
            if (!anchor.isHeroPedestal || keepout.signedClearance(anchor.position) < 0.45f) continue;
            mgfx::math::mat4 xf = glm::translate(mgfx::math::mat4(1.0f), anchor.position);
            xf = glm::rotate(xf, anchor.facingYawRadians, mgfx::math::vec3(0.0f, 1.0f, 0.0f));
            trunkPacker.addInstance(xf);
            for (const auto& nd : bonsaiGraph.nodes) {
                if (nd.kind == math2B::PatternNodeKind::Tip && (nd.parentNode % 5u == 0u)) {
                    padPacker.addInstance(glm::translate(xf, nd.position));
                }
            }
        }
        (void)trunkPacker.emitIntoCompiler(compiler, "fallback_bonsai_trunks", bonsaiMeshIdx, barkMat, 16.0f);
        (void)padPacker.emitIntoCompiler(compiler, "fallback_bonsai_blossoms", padIdx, blossomMat, 16.0f, true, true);
#endif
    }

    // 4. L3 Bioluminescent *MyceliumNetwork* Anastomosis Root Webs Creeping Across the Sunken Basins:
    if (enclosedSanctuaryHull && (form.botanicalOrganic > 0.20f || form.cyberCircuitry > 0.35f)) {
        surfaces::LivingPhaseBankSpec mycBankSpec{};
        mycBankSpec.baseName = "room03b_garden_mycelium";
        mycBankSpec.emissiveColor = glm::mix(form.emissivePrimary, form.emissiveSecondary, 0.28f);
        mycBankSpec.baseStrength = 0.62f;
        mycBankSpec.pulseAmplitude = 0.68f;
        mycBankSpec.pulseFrequencyHz = 0.24f;
        mycBankSpec.solitonSpeed = 0.34f;
        const auto mycBank = surfaces::compileLivingPhaseBank(compiler, mycBankSpec);

        patterns::MyceliumNetworkParams mycParams{};
        mycParams.domainMin = {-0.95f, -4.60f};
        mycParams.domainMax = { 0.95f,  4.60f};
        mycParams.embedOnXZPlane = true;
        mycParams.planeCoord = 0.0f;
        mycParams.sporeRootCount = 3u;
        mycParams.initialTipsPerSpore = 4u;
        mycParams.maxSteps = 38u;
        mycParams.maxNodes = 420u;
        mycParams.activeFraction = std::clamp(0.35f + 0.45f * rho, 0.25f, 1.0f);
        mycParams.tipRadius = 0.006f;
        mycParams.maxRootRadius = 0.022f;
        const auto mycGraph = patterns::generateMyceliumNetwork(
            mycParams, rootSeed.child("mycelium_garden_web"));

        geometry::TubeSweepParams mycSweep{};
        mycSweep.name = "room03b_mycelium_hyphae";
        mycSweep.radialSegments = gardenBudget.splineRadialSegmentsTwig;
        mycSweep.splineSubdivisions = 2u;
        mycSweep.stampNormalizedArcLengthInUvY = true;
        auto mycMesh = geometry::sweepPatternGraph(mycGraph, mycSweep);
        const auto mycMeshIdx = compiler.addMesh(std::move(mycMesh), /*partitionIntoChunks=*/false);

        const float leftMidX = 0.5f * (floorInfo.leftBasinMinXZ.x + floorInfo.leftBasinMaxXZ.x);
        const float rightMidX = 0.5f * (floorInfo.rightBasinMinXZ.x + floorInfo.rightBasinMaxXZ.x);
        const float basinMidZ = -3.0f;

        compiler.addLivingObject(
            "garden_mycelium_web_left",
            mycMeshIdx,
            mycBank.materialForBucket(1u),
            mycBank.channelForBucket(1u),
            glm::translate(mgfx::math::mat4(1.0f), {leftMidX, gardenY + 0.028f, basinMidZ}));
        compiler.addLivingObject(
            "garden_mycelium_web_right",
            mycMeshIdx,
            mycBank.materialForBucket(3u),
            mycBank.channelForBucket(3u),
            glm::translate(mgfx::math::mat4(1.0f), {rightMidX, gardenY + 0.028f, basinMidZ}));
    }

    return compiler.finalize(&keepout);
}

} // namespace mdojo::procedural2B::detail
