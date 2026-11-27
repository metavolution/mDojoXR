#include "mgfx/procedural2B/worlds/ZenBotanicalDojoWorld.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/procedural2B/Proc2BConfig.h"
#include "mgfx/procedural2B/core/QualityBudgetMatrix.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/environment/ArchitecturalGrammar.h"
#include "mgfx/procedural2B/environment/DojoCourtFloorSynthesizer.h"
#include "mgfx/procedural2B/geometry/InstancingPacker.h"
#include "mgfx/procedural2B/geometry/ReliefExtruder.h"
#include "mgfx/procedural2B/geometry/TubeSweeper.h"
#include "mgfx/procedural2B/patterns/CircuitRouter.h"
#include "mgfx/procedural2B/patterns/HoneycombVoronoi.h"
#include "mgfx/procedural2B/patterns/MyceliumNetwork.h"
#include "mgfx/procedural2B/patterns/PhyllotaxisLSystem.h"
#include "mgfx/procedural2B/patterns/ReactionDiffusion.h"
#include "mgfx/procedural2B/patterns/SpaceColonization.h"
#include "mgfx/procedural2B/patterns/ZenSandField.h"
#include "mgfx/procedural2B/surfaces/LivingMaterialCompiler.h"
#include "mgfx/procedural2B/surfaces/PatternTextureBaker.h"
#include "mgfx/procedural2B/surfaces/SculpturalLightBaker.h"
#include "mgfx/procedural2B/environment/StarfieldNebula2B.h"

#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
#if __has_include("mgfx/procedural2B/botany/BonsaiSynthesizer.h")
#define MGFX_PROC2B_USE_RICH_BOTANY 1
#include "mgfx/procedural2B/botany/BambooSynthesizer.h"
#include "mgfx/procedural2B/botany/BonsaiSynthesizer.h"
#include "mgfx/procedural2B/botany/FloralMossSynthesizer.h"
#endif
#endif

namespace mgfx::procedural2B::worlds {

CompiledWorld compileZenBotanicalDojoWorld(
    const ZenBotanicalDojoRecipe& recipe,
    const ISpatialKeepoutField* keepout,
    core::TaskGraph* optionalTaskGraph) {
    const ResolvedProc2BBudget budget = resolveQualityBudget(recipe.tier, recipe.featureDensity);
    const SeedTree rootSeed(recipe.masterSeed);
    SceneCompiler compiler(recipe.worldId, recipe.masterSeed, budget);

    const auto& form = recipe.form;
    const float rho = budget.clampedDensity;

    // 1. Synthesize Pattern Fields for L0 Toksvig-filtered PBR + Linear-.a Emissive Textures:
    patterns::CircuitRouterParams wallCircuitParams{};
    wallCircuitParams.symmetry = patterns::CircuitSymmetryMode::QuadrantD2;
    wallCircuitParams.busBundleCount = static_cast<std::uint32_t>(std::lround(4.0f + 5.0f * form.cyberCircuitry));
    wallCircuitParams.lanesPerBundle = 3u;
    wallCircuitParams.activeFraction = std::clamp(0.35f + 0.65f * form.cyberCircuitry, 0.15f, 1.0f);
    const auto wallCircuitGraph = patterns::generateCircuitPattern(
        wallCircuitParams, rootSeed.child("tex/wall_circuit"));

    patterns::MyceliumNetworkParams deckMycParams{};
    deckMycParams.sporeRootCount = 4u;
    deckMycParams.initialTipsPerSpore = 5u;
    deckMycParams.maxSteps = 42u;
    deckMycParams.activeFraction = std::clamp(0.35f + 0.55f * form.botanicalOrganic, 0.2f, 1.0f);
    const auto deckMyceliumGraph = patterns::generateMyceliumNetwork(
        deckMycParams, rootSeed.child("tex/deck_mycelium"));

    patterns::HoneycombVoronoiParams kumikoParams{};
    kumikoParams.mode = patterns::CellularPatternMode::KumikoAsanoha;
    kumikoParams.hexRadius = 0.24f;
    kumikoParams.ribHalfWidth = 0.015f;
    const auto kumikoField = patterns::generateHoneycombVoronoi(
        kumikoParams, rootSeed.child("tex/kumiko"));

    patterns::ReactionDiffusionParams rdParams{};
    rdParams.preset = patterns::GrayScottPreset::Lichen;
    rdParams.width = budget.reactionDiffusionGridSize;
    rdParams.height = budget.reactionDiffusionGridSize;
    rdParams.steps = budget.reactionDiffusionSteps;
    const auto lichenField = patterns::solveReactionDiffusion(
        rdParams, rootSeed.child("tex/lichen"), optionalTaskGraph);

    surfaces::TextureBakeParams tileBake{};
    tileBake.width = budget.baseTileResolution;
    tileBake.height = budget.baseTileResolution;
    tileBake.bakeNormalAndOrm = true;

    surfaces::TextureBakeParams wallBake = tileBake;
    wallBake.retainEmissiveInBaseColorAlpha = budget.selectiveUnlitArchitecture;

    const auto wallTexSet = surfaces::bakeProceduralTextureSet(
        surfaces::makeTimberWithInlayEvaluator(
            form.timberPrimary,
            form.timberDark,
            form.emissivePrimary,
            rootSeed.child("tex/wall_eval"),
            form.cyberCircuitry > 0.12f ? &wallCircuitGraph : nullptr),
        wallBake, optionalTaskGraph);
    const auto wallTex = surfaces::registerBakedTextures(
        compiler, "procedural2B://" + recipe.worldId + "/wall_timber", wallTexSet);

    surfaces::RegisteredTextureIndices deckTex{};
    if (!recipe.useConformingCourtFloor) {
        const auto deckTexSet = surfaces::bakeProceduralTextureSet(
            surfaces::makeTimberWithInlayEvaluator(
                form.timberPrimary * 0.82f,
                form.timberDark * 0.90f,
                form.emissivePrimary * 0.85f,
                rootSeed.child("tex/deck_eval"),
                form.botanicalOrganic > 0.35f ? &deckMyceliumGraph : &wallCircuitGraph,
                {-1.0f, -1.0f}, {1.0f, 1.0f}, 0.46f),
            tileBake, optionalTaskGraph);
        deckTex = surfaces::registerBakedTextures(
            compiler, "procedural2B://" + recipe.worldId + "/engawa_deck", deckTexSet);
    }

    surfaces::TextureBakeParams kumikoBake = tileBake;
    kumikoBake.bakeNormalAndOrm = !budget.selectiveUnlitArchitecture;
    const auto kumikoTexSet = surfaces::bakeProceduralTextureSet(
        surfaces::makeKumikoScreenEvaluator(
            kumikoField,
            form.timberDark * 1.15f,
            glm::mix(math::vec3(0.95f, 0.88f, 0.74f), form.emissiveSecondary, 0.45f),
            0.45f + 0.40f * form.sacredLuminance),
        kumikoBake, optionalTaskGraph);
    const auto kumikoTex = surfaces::registerBakedTextures(
        compiler, "procedural2B://" + recipe.worldId + "/kumiko_shoji", kumikoTexSet);

    const auto stoneTexSet = surfaces::bakeProceduralTextureSet(
        surfaces::makeStonePatinaEvaluator(
            form.stonePrimary,
            glm::mix(math::vec3(0.24f, 0.38f, 0.22f), form.emissivePrimary * 0.45f, form.cyberCircuitry * 0.35f),
            rootSeed.child("tex/stone_eval"),
            form.weatheredPatina > 0.15f ? &lichenField : nullptr),
        tileBake, optionalTaskGraph);
    const auto stoneTex = surfaces::registerBakedTextures(
        compiler, "procedural2B://" + recipe.worldId + "/stone_patina", stoneTexSet);

    surfaces::RegisteredTextureIndices barkTex{};
    if (form.botanicalOrganic > 0.08f) {
        const auto barkTexSet = surfaces::bakeProceduralTextureSet(
            surfaces::makeBotanicalSurfaceEvaluator(
                {0.34f, 0.23f, 0.15f}, {0.14f, 0.09f, 0.06f},
                rootSeed.child("tex/bark_eval"), /*isFissuredBark=*/true),
            tileBake, optionalTaskGraph);
        barkTex = surfaces::registerBakedTextures(
            compiler, "procedural2B://" + recipe.worldId + "/bonsai_bark", barkTexSet);
    }

    // 2. Compile 3-Class Semantic Material Palette (`TexturedUnlit` / `CorePbr` / `ExtendedPbr`):
    environment::ArchitecturalMaterialSet archMats{};

    {
        SemanticMaterialSpec wallMat{};
        wallMat.name = "sanctuary_wall_inlay";
        wallMat.role = SemanticMaterialRole::ArchitecturalBackdrop;
        wallMat.baseColorTex = wallTex.baseColorTex;
        wallMat.normalTex = wallTex.normalTex;
        wallMat.metallicRoughnessTex = wallTex.ormTex;
        wallMat.occlusionTex = wallTex.ormTex;
        wallMat.emissiveFactor = form.emissivePrimary;
        wallMat.emissiveStrength = 0.55f + 0.85f * form.cyberCircuitry;
        archMats.backdropWallPanel = compiler.addSemanticMaterial(wallMat);
    }
    {
        SemanticMaterialSpec deckMat{};
        deckMat.name = "engawa_meditation_deck";
        deckMat.role = SemanticMaterialRole::PrimaryDielectric;
        deckMat.baseColorTex = deckTex.baseColorTex;
        deckMat.normalTex = deckTex.normalTex;
        deckMat.metallicRoughnessTex = deckTex.ormTex;
        deckMat.occlusionTex = deckTex.ormTex;
        deckMat.roughnessFactor = 0.48f;
        deckMat.emissiveFactor = form.emissivePrimary;
        deckMat.emissiveStrength = 0.38f;
        archMats.deckFloor = compiler.addSemanticMaterial(deckMat);
    }
    {
        SemanticMaterialSpec screenMat{};
        screenMat.name = "kumiko_washi_screen";
        screenMat.role = SemanticMaterialRole::ArchitecturalBackdrop;
        screenMat.baseColorTex = kumikoTex.baseColorTex;
        screenMat.normalTex = kumikoTex.normalTex;
        screenMat.metallicRoughnessTex = kumikoTex.ormTex;
        screenMat.occlusionTex = kumikoTex.ormTex;
        screenMat.emissiveFactor = form.emissiveSecondary;
        screenMat.emissiveStrength = 0.95f + 0.75f * form.sacredLuminance;
        archMats.kumikoScreen = compiler.addSemanticMaterial(screenMat);
    }
    {
        SemanticMaterialSpec frameMat{};
        frameMat.name = "hinoki_structural_timber";
        frameMat.role = SemanticMaterialRole::PrimaryDielectric;
        frameMat.baseColorTex = wallTex.baseColorTex;
        frameMat.normalTex = wallTex.normalTex;
        frameMat.metallicRoughnessTex = wallTex.ormTex;
        frameMat.occlusionTex = wallTex.ormTex;
        frameMat.baseColorFactor = {0.82f, 0.78f, 0.74f, 1.0f};
        frameMat.roughnessFactor = 0.62f;
        archMats.structuralTimberOrMetal = compiler.addSemanticMaterial(frameMat);
    }
    {
        SemanticMaterialSpec stoneMat{};
        stoneMat.name = "weathered_garden_stone";
        stoneMat.role = SemanticMaterialRole::PrimaryDielectric;
        stoneMat.baseColorTex = stoneTex.baseColorTex;
        stoneMat.normalTex = stoneTex.normalTex;
        stoneMat.metallicRoughnessTex = stoneTex.ormTex;
        stoneMat.occlusionTex = stoneTex.ormTex;
        stoneMat.roughnessFactor = 0.85f;
        archMats.stoneCurbAndPlinth = compiler.addSemanticMaterial(stoneMat);
    }
    {
        // Hero ExtendedPbr Clearcoat Lacquered Torii Portal:
        SemanticMaterialSpec toriiMat{};
        toriiMat.name = "hero_urushi_lacquer_torii";
        toriiMat.role = SemanticMaterialRole::HeroCoatOrMetal;
        toriiMat.baseColorFactor = {
            glm::mix(0.68f, form.timberPrimary.x, form.monolithicGravity * 0.7f),
            glm::mix(0.11f, form.timberPrimary.y, form.monolithicGravity * 0.7f),
            glm::mix(0.08f, form.timberPrimary.z, form.monolithicGravity * 0.7f),
            1.0f};
        toriiMat.roughnessFactor = 0.24f;
        toriiMat.metallicFactor = 0.08f + 0.45f * form.monolithicGravity;
        toriiMat.clearcoat = 0.92f;
        toriiMat.clearcoatRoughness = 0.06f;
        archMats.heroLacquerTorii = compiler.addSemanticMaterial(toriiMat);
    }

    surfaces::LivingPhaseBankSpec conduitSpec{};
    conduitSpec.baseName = "sanctuary_bio_circuit";
    conduitSpec.emissiveColor = form.emissivePrimary;
    conduitSpec.baseStrength = 0.70f;
    conduitSpec.pulseAmplitude = 0.75f;
    conduitSpec.pulseFrequencyHz = 0.28f;
    conduitSpec.solitonSpeed = 0.42f;
    archMats.livingConduitBank = surfaces::compileLivingPhaseBank(compiler, conduitSpec);
    archMats.hasLivingConduits = true;

    // 3. Configure Sculptural Light Rig & Synthesize Modular Sanctuary Architecture:
    surfaces::SculpturalLightRig baseRig{};
    baseRig.skyIrradiance = glm::mix(math::vec3(0.32f, 0.38f, 0.52f),
                                     math::vec3(0.82f, 0.86f, 0.95f),
                                     form.sacredLuminance);
    baseRig.groundIrradiance = glm::mix(math::vec3(0.12f, 0.11f, 0.13f),
                                        math::vec3(0.38f, 0.34f, 0.29f),
                                        form.sacredLuminance);
    baseRig.keyDirection = glm::normalize(math::vec3(-0.38f, 0.82f, -0.42f));
    baseRig.keyColor = glm::mix(math::vec3(0.75f, 0.82f, 1.0f),
                                math::vec3(1.08f, 0.96f, 0.84f),
                                form.sacredLuminance);

    environment::ArchitecturalGrammarParams archParams{};
    archParams.floorY = recipe.floorY;
    archParams.ceilingHeight = recipe.ceilingHeight;
    archParams.deckHalfWidthX = recipe.deckHalfWidthX;
    archParams.deckHalfDepthZ = recipe.deckHalfDepthZ;
    archParams.centerZ = recipe.centerZ;
    archParams.hallHalfWidthX = recipe.hallHalfWidthX;
    archParams.hallHalfDepthZ = recipe.hallHalfDepthZ;
    archParams.sideBayCount = recipe.enclosedSixBaySanctuary ? 6u : 5u;
    archParams.openFrontHangarPortal = recipe.openFrontPortal;
    archParams.emitDeckAndCurbs = !recipe.useConformingCourtFloor;
    archParams.enclosedSanctuaryDetail = recipe.enclosedSixBaySanctuary;
    archParams.openSkylightOculus = recipe.openSkylightOculus;
    archParams.cantedButtressTilt = 0.08f * form.monolithicGravity;
    archParams.circuitReliefAmount = form.cyberCircuitry;

    if (recipe.useConformingCourtFloor) {
        environment::DojoCourtFloorParams fp{};
        fp.uriPrefix = "procedural2B://" + recipe.worldId + "/court_floor";
        fp.floorY = recipe.floorY;
        fp.centerZ = recipe.centerZ;
        fp.courtHalfWidthX = 2.50f;
        fp.courtHalfDepthZ = 5.00f;
        fp.engawaHalfWidthX = recipe.deckHalfWidthX;
        fp.foreDeckHalfDepthZ = std::min(recipe.deckHalfDepthZ + 3.60f, recipe.hallHalfDepthZ - 1.90f);
        fp.aftDeckHalfDepthZ = recipe.hallHalfDepthZ;
        fp.hallHalfWidthX = recipe.hallHalfWidthX;
        fp.hallHalfDepthZ = recipe.hallHalfDepthZ;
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
        (void)environment::synthesizeDojoCourtFloor(
            compiler, fp, baseRig, rootSeed.child("conforming_court_floor"), optionalTaskGraph);
    }

    const auto archOut = environment::synthesizeSanctuaryArchitecture(
        compiler, archParams, archMats, baseRig, rootSeed.child("architecture"), keepout);

    if (recipe.includeSkylightStarfield) {
        environment::StarfieldNebulaParams starParams{};
        starParams.domeRadius = 42.0f;
        starParams.centerOffset = {0.0f, recipe.floorY + 2.0f, recipe.centerZ};
        starParams.hemisphereFrontOnly = recipe.openFrontPortal;
        starParams.maxStars = (budget.tier == PerformanceTier::High) ? 420u : 220u;
        starParams.nebulaRibbonCount = (budget.tier == PerformanceTier::High) ? 6u : 4u;
        starParams.featureDensity = rho;
        starParams.primaryNebulaColor = form.emissivePrimary;
        starParams.secondaryNebulaColor = form.emissiveSecondary;
        environment::synthesizeStarfieldAndNebula2B(compiler, starParams, rootSeed.child("skylight_starfield"));
    }

    surfaces::SculpturalLightRig fullRig = baseRig;
    fullRig.floorY = archOut.gardenBedY;
    fullRig.bounceEmitters = archOut.emitters;

    // 4. Sunken *Kare-sansui* Raked Gravel Garden + Prefix-Stable *Iwakura* Boulder Islands:
    std::vector<patterns::ZenStoneFootprint> boulderFootprints;
    struct PlacedBoulder {
        math::vec3 pos{0.0f};
        math::vec3 radii{0.4f};
        float yaw = 0.0f;
        std::uint32_t protoIdx = 0u;
    };
    std::vector<PlacedBoulder> placedBoulders;
    {
        SeedStream rockRng = rootSeed.child("garden/boulders").stream();
        const SeedTree rockRank = rootSeed.child("garden/boulder_rank");
        const float activeFrac = std::clamp(rho / 1.6f, 0.25f, 1.0f);
        constexpr std::uint32_t kMaxCandidateBoulders = 14u;

        for (std::uint32_t i = 0; i < kMaxCandidateBoulders; ++i) {
            // Place boulders in the sunken moat channels (left, right, and altar -Z moat):
            const int zone = i % 3;
            math::vec2 xz{};
            if (zone == 0) {
                xz = {
                    rockRng.range(-recipe.hallHalfWidthX + 1.1f, -recipe.deckHalfWidthX - 0.85f),
                    recipe.centerZ + rockRng.range(-recipe.deckHalfDepthZ * 0.85f, recipe.deckHalfDepthZ * 0.85f),
                };
            } else if (zone == 1) {
                xz = {
                    rockRng.range(recipe.deckHalfWidthX + 0.85f, recipe.hallHalfWidthX - 1.1f),
                    recipe.centerZ + rockRng.range(-recipe.deckHalfDepthZ * 0.85f, recipe.deckHalfDepthZ * 0.85f),
                };
            } else {
                xz = {
                    rockRng.range(-recipe.deckHalfWidthX * 0.8f, recipe.deckHalfWidthX * 0.8f),
                    rockRng.range(recipe.centerZ - recipe.hallHalfDepthZ + 1.2f,
                                  recipe.centerZ - recipe.deckHalfDepthZ - 1.1f),
                };
            }
            const math::vec3 radii{
                rockRng.range(0.32f, 0.62f),
                rockRng.range(0.24f, 0.48f),
                rockRng.range(0.28f, 0.54f),
            };
            const float yaw = rockRng.range(0.0f, 6.2831853f);

            if (rockRank.densityRank(i) > activeFrac) continue;
            if (keepout != nullptr &&
                keepout->signedClearance({xz.x, recipe.floorY, xz.y}) < radii.x + 0.25f) {
                continue;
            }

            boulderFootprints.push_back(patterns::ZenStoneFootprint{
                .center = xz,
                .radii = {radii.x * 1.08f, radii.z * 1.08f},
                .rotationRadians = yaw,
                .apronMoundHeight = 0.042f,
            });
            placedBoulders.push_back(PlacedBoulder{
                .pos = {xz.x, archOut.gardenBedY, xz.y},
                .radii = radii,
                .yaw = yaw,
                .protoIdx = i % 3u,
            });
        }

        patterns::ZenSandFieldParams sandParams{};
        sandParams.rakeStyle = patterns::ZenRakeStyle::MeanderingStream;
        sandParams.rakeDirection = {0.0f, 1.0f};
        sandParams.grooveWavelength = 0.20f;
        sandParams.grooveAmplitude = 0.018f;
        sandParams.stones = boulderFootprints;
        const patterns::ZenSandField sandField(sandParams, rootSeed.child("garden/sand_field"));

        SemanticMaterialSpec sandMatSpec{};
        sandMatSpec.name = "karesansui_raked_gravel";
        sandMatSpec.role = SemanticMaterialRole::ArchitecturalBackdrop;
        sandMatSpec.baseColorFactor = {form.sandTint.x, form.sandTint.y, form.sandTint.z, 1.0f};
        sandMatSpec.roughnessFactor = 0.86f;
        const auto sandMat = compiler.addSemanticMaterial(sandMatSpec);

        const std::uint32_t sandRes = (budget.tier == PerformanceTier::High) ? 96u : 56u;
        auto sandMesh = geometry::buildZenSandBasinMesh(
            "karesansui_gravel_bed",
            sandField,
            archOut.gardenMinXZ,
            archOut.gardenMaxXZ,
            sandRes, sandRes,
            archOut.gardenBedY,
            0.65f);
        surfaces::bakeSculpturalVertexLighting(
            sandMesh, fullRig, budget.tier, SemanticMaterialRole::ArchitecturalBackdrop);
        const auto sandIdx = compiler.addMesh(std::move(sandMesh));
        compiler.addObject("karesansui_sand_garden", sandIdx, sandMat, math::mat4(1.0f), false);

        // Emit 3 distinct sculpted boulder archetypes instanced across all placed islands:
        scene::MeshIndex boulderProtos[3]{scene::kInvalidIndex, scene::kInvalidIndex, scene::kInvalidIndex};
        const std::uint32_t bLat = (budget.tier == PerformanceTier::High) ? 16u : 10u;
        const std::uint32_t bLon = (budget.tier == PerformanceTier::High) ? 22u : 14u;
        for (std::uint32_t p = 0; p < 3u; ++p) {
            auto bm = geometry::buildZenBoulderMesh(
                "iwakura_boulder_" + std::to_string(p),
                {1.0f, 1.0f, 1.0f}, bLat, bLon,
                rootSeed.child("garden/boulder_mesh_" + std::to_string(p)));
            boulderProtos[p] = compiler.addMesh(std::move(bm), /*partitionIntoChunks=*/false);
        }

        geometry::SpatialInstancePacker rockPackers[3];
        for (const auto& rb : placedBoulders) {
            math::mat4 xf = glm::translate(math::mat4(1.0f), rb.pos);
            xf = glm::rotate(xf, rb.yaw, math::vec3(0.0f, 1.0f, 0.0f));
            xf = glm::scale(xf, rb.radii);
            rockPackers[rb.protoIdx].addInstance(xf);
        }
        for (std::uint32_t p = 0; p < 3u; ++p) {
            (void)rockPackers[p].emitIntoCompiler(
                compiler, "iwakura_boulders_" + std::to_string(p),
                boulderProtos[p], archMats.stoneCurbAndPlinth, 12.0f);
        }
    }

    // 5. Botanical Specimens (Hero Pedestal Bonsai, Perimeter Bamboo Groves, Iridescent Lotus & Moss):
    if (form.botanicalOrganic > 0.08f) {
        SemanticMaterialSpec barkMatSpec{};
        barkMatSpec.name = "bonsai_gnarled_bark";
        barkMatSpec.role = SemanticMaterialRole::PrimaryDielectric;
        barkMatSpec.baseColorTex = barkTex.baseColorTex;
        barkMatSpec.normalTex = barkTex.normalTex;
        barkMatSpec.metallicRoughnessTex = barkTex.ormTex;
        barkMatSpec.occlusionTex = barkTex.ormTex;
        barkMatSpec.roughnessFactor = 0.84f;
        const auto barkMat = compiler.addSemanticMaterial(barkMatSpec);

        // Hero ExtendedPbr Thin-Film Iridescent Botanical Blossom / Foliage Material:
        SemanticMaterialSpec blossomMatSpec{};
        blossomMatSpec.name = "iridescent_zen_blossom";
        blossomMatSpec.role = SemanticMaterialRole::HeroIridescent;
        blossomMatSpec.baseColorFactor = {0.92f, 0.74f, 0.86f, 1.0f};
        blossomMatSpec.roughnessFactor = 0.28f;
        blossomMatSpec.iridescenceFactor = 0.88f;
        blossomMatSpec.iridescenceIor = 1.34f;
        blossomMatSpec.iridescenceThicknessMin = 160.0f;
        blossomMatSpec.iridescenceThicknessMax = 440.0f;
        blossomMatSpec.emissiveFactor = form.emissivePrimary * 0.45f + math::vec3(0.35f, 0.15f, 0.25f);
        blossomMatSpec.emissiveStrength = 0.35f;
        blossomMatSpec.doubleSided = true;
        const auto blossomMat = compiler.addSemanticMaterial(blossomMatSpec);

#if defined(MGFX_PROC2B_USE_RICH_BOTANY)
        // Phase P5 dedicated multi-organ botanical synthesizers:
        botany::BonsaiSynthesisMaterials bonsaiMats{
            .barkMaterial = barkMat,
            .foliageMaterial = compiler.addSemanticMaterial(SemanticMaterialSpec{
                .name = "bonsai_pine_foliage",
                .role = SemanticMaterialRole::PrimaryDielectric,
                .baseColorFactor = {0.16f, 0.38f, 0.20f, 1.0f},
                .roughnessFactor = 0.68f,
                .sheenColorFactor = {0.22f, 0.45f, 0.25f},
                .sheenRoughnessFactor = 0.55f,
            }),
            .blossomMaterial = blossomMat,
        };
        std::uint32_t heroIdx = 0u;
        std::vector<math::vec3> bambooPockets;
        for (const auto& anchor : archOut.botanicalAnchors) {
            if (keepout != nullptr && keepout->signedClearance(anchor.position) < 0.45f) continue;
            if (anchor.isHeroPedestal) {
                botany::BonsaiParams bp{};
                bp.height = 1.55f;
                bp.crownRadius = anchor.maxRadius * 0.90f;
                bp.featureDensity = rho * form.botanicalOrganic;
                botany::synthesizeHeroBonsai(
                    compiler,
                    "hero_bonsai_" + std::to_string(heroIdx),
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
            groveParams.culmHeight = recipe.ceilingHeight * 0.84f;
            groveParams.featureDensity = rho * form.botanicalOrganic;
            botany::synthesizeBambooGroves(
                compiler,
                bambooPockets,
                groveParams,
                rootSeed.child("botany/bamboo_groves"));
        }

        std::vector<math::vec3> lotusCenters;
        for (const auto& rb : placedBoulders) {
            lotusCenters.push_back(rb.pos + math::vec3(0.0f, rb.radii.y * 0.52f, 0.0f));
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
        sc.maxAttractors = budget.maxSpaceColonizationAttractors;
        sc.activeFraction = std::clamp(0.45f + 0.45f * rho, 0.25f, 1.0f);
        sc.tipRadius = 0.011f;
        sc.maxRootRadius = 0.14f;
        const auto bonsaiGraph = patterns::generateSpaceColonization(
            sc, rootSeed.child("botany_fallback/bonsai"));

        geometry::TubeSweepParams sweep{};
        sweep.name = "fallback_bonsai_mesh";
        sweep.radialSegments = budget.splineRadialSegmentsPrimary;
        sweep.rootFlareScale = 0.38f;
        sweep.fluteLobeCount = 5u;
        sweep.fluteAmplitude = 0.22f;
        auto bonsaiMesh = geometry::sweepPatternGraph(bonsaiGraph, sweep);
        const auto bonsaiMeshIdx = compiler.addMesh(std::move(bonsaiMesh));

        auto crownOrb = geometry::buildZenBoulderMesh(
            "bonsai_foliage_pad", {0.36f, 0.16f, 0.34f}, 8u, 12u,
            rootSeed.child("botany_fallback/pad"));
        const auto padIdx = compiler.addMesh(std::move(crownOrb), false);

        geometry::SpatialInstancePacker trunkPacker;
        geometry::SpatialInstancePacker padPacker;
        for (const auto& anchor : archOut.botanicalAnchors) {
            if (!anchor.isHeroPedestal) continue;
            if (keepout != nullptr && keepout->signedClearance(anchor.position) < 0.45f) continue;
            math::mat4 xf = glm::translate(math::mat4(1.0f), anchor.position);
            xf = glm::rotate(xf, anchor.facingYawRadians, math::vec3(0.0f, 1.0f, 0.0f));
            trunkPacker.addInstance(xf);
            for (const auto& nd : bonsaiGraph.nodes) {
                if (nd.kind == math2B::PatternNodeKind::Tip && (nd.parentNode % 5u == 0u)) {
                    padPacker.addInstance(glm::translate(xf, nd.position));
                }
            }
        }
        (void)trunkPacker.emitIntoCompiler(compiler, "pedestal_bonsai_trunks", bonsaiMeshIdx, barkMat, 16.0f);
        (void)padPacker.emitIntoCompiler(compiler, "pedestal_bonsai_blossoms", padIdx, blossomMat, 16.0f, true, true);
#endif
    }

    // 6. Calibrated 3-Tint Sanctuary Atmosphere & Lighting (Directional Key + High-Tier Clustered Lights):
    pbr::Atmosphere atmo{};
    atmo.zenithTint = glm::mix(math::vec3(0.05f, 0.08f, 0.16f),
                               math::vec3(0.22f, 0.34f, 0.58f),
                               form.sacredLuminance);
    atmo.horizonTint = glm::mix(math::vec3(0.14f, 0.16f, 0.22f),
                                math::vec3(0.74f, 0.78f, 0.88f),
                                form.sacredLuminance);
    atmo.groundTint = glm::mix(math::vec3(0.06f, 0.05f, 0.07f),
                               math::vec3(0.24f, 0.21f, 0.18f),
                               form.sacredLuminance);
    atmo.worldRadiance = 0.42f + 0.48f * form.sacredLuminance;
    atmo.pulse = 0.0f;
    compiler.setAtmosphere(atmo);

    // Primary skylight / moonlight directional key:
    {
        pbr::LightDescriptor keyLight{};
        keyLight.kind = pbr::LightKind::Directional;
        keyLight.positionOrDirection = glm::normalize(math::vec3(0.38f, -0.82f, 0.42f));
        keyLight.color = baseRig.keyColor;
        keyLight.radiance = 1.8f + 1.8f * form.sacredLuminance;
        keyLight.castsShadow = (budget.tier == PerformanceTier::High);
        compiler.addPunctualLight(keyLight);
    }

    // High-tier Stage-3 clustered warm sanctuary lanterns & altar focal point lights:
    if (budget.emitClusteredPunctualLights) {
        std::uint32_t emitted = 0u;
        for (std::size_t i = 0; i < archOut.emitters.size() && emitted < budget.maxPunctualLights; i += 2u) {
            const auto& em = archOut.emitters[i];
            pbr::LightDescriptor pt{};
            pt.kind = pbr::LightKind::Point;
            pt.positionOrDirection = em.position;
            pt.color = em.linearColor;
            pt.radiance = 5.5f;
            pt.rangeMeters = em.radius * 1.25f;
            pt.falloffExponent = 2.0f;
            pt.castsShadow = false;
            compiler.addPunctualLight(pt);
            ++emitted;
        }
    }

    return compiler.finalize(keepout);
}

} // namespace mgfx::procedural2B::worlds
