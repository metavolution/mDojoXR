#include "mgfx/procedural2B/worlds/ForestLichtungWorld.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <mutex>
#include <numbers>
#include <optional>
#include <span>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/procedural2B/Proc2BConfig.h"
#include "mgfx/procedural2B/core/QualityBudgetMatrix.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/geometry/InstancingPacker.h"
#include "mgfx/procedural2B/geometry/ReliefExtruder.h"
#include "mgfx/procedural2B/geometry/TubeSweeper.h"
#include "mgfx/procedural2B/patterns/MyceliumNetwork.h"
#include "mgfx/procedural2B/patterns/ReactionDiffusion.h"
#include "mgfx/procedural2B/patterns/SpaceColonization.h"
#include "mgfx/procedural2B/surfaces/LivingMaterialCompiler.h"
#include "mgfx/procedural2B/surfaces/PatternTextureBaker.h"
#include "mgfx/procedural2B/surfaces/SculpturalLightBaker.h"
#include "mgfx/procedural2B/surfaces/SurfaceBakeCache.h"
#include "mgfx/procedural2B/environment/EcologicalFieldSet.h"
#include "mgfx/procedural2B/worlds/FormLanguage.h"

#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
#include "mgfx/procedural2B/botany/BambooSynthesizer.h"
#include "mgfx/procedural2B/botany/FloralMossSynthesizer.h"
#endif

namespace mgfx::procedural2B::worlds {

namespace {

scene::MeshData buildEcologicalTerrainMesh(
    const std::string& name,
    const environment::EcologicalFieldSet& eco,
    math::vec2 minXZ,
    math::vec2 maxXZ,
    std::uint32_t subdiv) {
    scene::MeshData m{};
    m.name = name;
    const std::uint32_t N = std::max(16u, subdiv);
    m.vertices.reserve(static_cast<std::size_t>(N + 1u) * (N + 1u));
    m.indices.reserve(static_cast<std::size_t>(N) * N * 6u);

    for (std::uint32_t iz = 0; iz <= N; ++iz) {
        const float tz = static_cast<float>(iz) / static_cast<float>(N);
        const float z = glm::mix(minXZ.y, maxXZ.y, tz);
        for (std::uint32_t ix = 0; ix <= N; ++ix) {
            const float tx = static_cast<float>(ix) / static_cast<float>(N);
            const float x = glm::mix(minXZ.x, maxXZ.x, tx);
            const math::vec2 xz{x, z};

            const float y = eco.terrainElevation(xz);
            const math::vec3 nrm = eco.terrainNormal(xz);
            const float moist = eco.soilMoisture(xz);
            const float sun = eco.canopyTransmittance(xz);

            // Blend sun-dappled emerald moss in moist ecotones with warm loam in dry clearings:
            const math::vec3 tint = glm::mix(
                math::vec3(0.46f, 0.38f, 0.28f),
                math::vec3(0.24f, 0.52f, 0.26f),
                moist) * (0.45f + 0.68f * sun);
            const math::vec3 tan = glm::normalize(math::vec3(1.0f, 0.0f, 0.0f) - nrm * nrm.x);

            m.vertices.push_back(scene::Vertex{
                .position = {x, y, z},
                .normal   = nrm,
                .uv       = {x * 0.28f, z * 0.28f},
                .color    = {tint.x, tint.y, tint.z, 1.0f},
                .tangent  = {tan.x, tan.y, tan.z, 1.0f},
            });
        }
    }

    const std::uint32_t stride = N + 1u;
    for (std::uint32_t iz = 0; iz < N; ++iz) {
        for (std::uint32_t ix = 0; ix < N; ++ix) {
            const std::uint32_t i00 = iz * stride + ix;
            const std::uint32_t i10 = i00 + 1u;
            const std::uint32_t i01 = (iz + 1u) * stride + ix;
            const std::uint32_t i11 = i01 + 1u;
            m.indices.insert(m.indices.end(), {i00, i01, i10, i10, i01, i11});
        }
    }
    return m;
}

void appendBakeParamsToKey(surfaces::SurfaceBakeKeyBuilder& key, const surfaces::TextureBakeParams& p) {
    key.u32(p.width);
    key.u32(p.height);
    key.scalar(p.normalHeightScale);
    key.scalar(p.toksvigStrength);
    key.boolean(p.seamlessWrap);
    key.boolean(p.bakeNormalAndOrm);
    key.boolean(p.bakeBaseColor);
    key.boolean(p.bakeNormal);
    key.boolean(p.bakeOrm);
    key.boolean(p.retainEmissiveInBaseColorAlpha);
    key.u32(static_cast<std::uint32_t>(p.compression));
    key.u32(static_cast<std::uint32_t>(p.dimensionPolicy));
    key.u32(p.samplesPerAxis);
}

struct CachedForestBakeEntry {
    std::optional<std::vector<std::uint8_t>> key;
    std::function<surfaces::SurfaceFieldEvaluator()> makeEvaluator;
    surfaces::TextureBakeParams params{};
};

std::vector<surfaces::BakedTextureSet> bakeCachedForestTextures(
    std::span<CachedForestBakeEntry> entries,
    core::TaskGraph* optionalTaskGraph) {
    for (const auto& entry : entries) {
        (void)surfaces::estimateTextureBakeWorkingBytes(entry.params);
    }
#if defined(__ANDROID__)
    constexpr std::size_t kCacheCapacityBytes = 2ull * 1024ull * 1024ull;
#else
    constexpr std::size_t kCacheCapacityBytes = 8ull * 1024ull * 1024ull;
#endif
    static std::mutex s_cacheMutex;
    static surfaces::SurfaceBakeCache s_cache(kCacheCapacityBytes, 16u);

    std::vector<surfaces::BakedTextureSet> results(entries.size());
    std::vector<std::size_t> missIndices;
    std::vector<surfaces::PatternTextureBakeRequest> missRequests;
    missIndices.reserve(entries.size());
    missRequests.reserve(entries.size());

    {
        std::lock_guard<std::mutex> lock(s_cacheMutex);
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].key) {
                if (auto hit = s_cache.find(*entries[i].key)) {
                    results[i] = std::move(*hit);
                    continue;
                }
            }
            missIndices.push_back(i);
        }
    }

    if (!missIndices.empty()) {
        for (const std::size_t idx : missIndices) {
            missRequests.push_back(surfaces::PatternTextureBakeRequest{
                .evaluator = entries[idx].makeEvaluator(),
                .params = entries[idx].params,
            });
        }
        auto bakedMisses = surfaces::bakePatternTextureSetBatch(missRequests, optionalTaskGraph);
        std::lock_guard<std::mutex> lock(s_cacheMutex);
        for (std::size_t k = 0; k < missIndices.size(); ++k) {
            const std::size_t idx = missIndices[k];
            results[idx] = std::move(bakedMisses[k]);
            if (entries[idx].key) {
                s_cache.insert(std::move(*entries[idx].key), results[idx]);
            }
        }
    }
    return results;
}

} // namespace

CompiledWorld compileForestLichtungWorld(
    const ForestLichtungRecipe& recipe,
    const ISpatialKeepoutField* keepout,
    core::TaskGraph* optionalTaskGraph) {
    ResolvedProc2BBudget budget = resolveQualityBudget(recipe.tier, recipe.featureDensity);
    if (recipe.mobileDirectBudget || recipe.mobileMediumBudget) {
        applyMobileDirectProc2BBudget(
            budget, recipe.allowSelectiveUnlit, recipe.mobileMediumBudget);
    }
    const SeedTree rootSeed(recipe.masterSeed);
    SceneCompiler compiler(recipe.worldId, recipe.masterSeed, budget);

    const FormLanguageVector form = presets::forestLichtung();
    const float rho = budget.clampedDensity;

    environment::EcologicalFieldConfig ecoCfg{};
    ecoCfg.clearingCenterXZ = {0.0f, recipe.centerZ};
    ecoCfg.clearingInnerRadius = recipe.clearingInnerRadius;
    ecoCfg.clearingOuterRadius = recipe.clearingInnerRadius + 6.5f;
    ecoCfg.baseFloorY = recipe.floorY;
    ecoCfg.valleyRiseHeight = 2.4f;
    const environment::EcologicalFieldSet eco(ecoCfg, rootSeed.child("ecology"), keepout);

    // 1. Reaction-Diffusion Moss/Lichen + Fissured Ancient Bark Textures:
    patterns::ReactionDiffusionParams rdParams{};
    rdParams.preset = patterns::GrayScottPreset::Coral;
    rdParams.width = budget.reactionDiffusionGridSize;
    rdParams.height = budget.reactionDiffusionGridSize;
    rdParams.steps = budget.reactionDiffusionSteps;

    surfaces::TextureBakeParams tileBake{};
    tileBake.width = budget.baseTileResolution;
    tileBake.height = budget.baseTileResolution;
    tileBake.bakeNormalAndOrm = true;

    surfaces::SurfaceBakeKeyBuilder groundKey;
    groundKey.text("forest-ground-v1");
    groundKey.u32(static_cast<std::uint32_t>(rdParams.preset));
    groundKey.u32(rdParams.width);
    groundKey.u32(rdParams.height);
    groundKey.u32(rdParams.steps);
    groundKey.u64(rootSeed.child("moss_rd").key());
    groundKey.u64(rootSeed.child("tex_ground").key());
    appendBakeParamsToKey(groundKey, tileBake);

    surfaces::SurfaceBakeKeyBuilder barkKey;
    barkKey.text("forest-bark-v1");
    barkKey.u64(rootSeed.child("tex_bark").key());
    appendBakeParamsToKey(barkKey, tileBake);

    // Keep mossRd alive across the entire concurrent bakePatternTextureSetBatch call
    // when groundKey misses cache (evaluated lazily only on cache miss).
    std::optional<patterns::ReactionDiffusionField> mossRd;
    std::array<CachedForestBakeEntry, 2> bakeEntries{{
        {
            .key = std::move(groundKey).finish(),
            .makeEvaluator = [&]() {
                mossRd.emplace(patterns::solveReactionDiffusion(
                    rdParams, rootSeed.child("moss_rd"), optionalTaskGraph));
                return surfaces::makeStonePatinaEvaluator(
                    {0.28f, 0.24f, 0.19f}, {0.20f, 0.44f, 0.18f},
                    rootSeed.child("tex_ground"), &*mossRd);
            },
            .params = tileBake,
        },
        {
            .key = std::move(barkKey).finish(),
            .makeEvaluator = [&]() {
                return surfaces::makeBotanicalSurfaceEvaluator(
                    {0.32f, 0.22f, 0.14f}, {0.13f, 0.08f, 0.05f},
                    rootSeed.child("tex_bark"), true);
            },
            .params = tileBake,
        },
    }};
    const auto bakedTextures = bakeCachedForestTextures(bakeEntries, optionalTaskGraph);

    const auto groundTex = surfaces::registerBakedTextures(
        compiler,
        "procedural2B://" + recipe.worldId + "/forest_loam_moss",
        bakedTextures[0]);

    const auto barkTex = surfaces::registerBakedTextures(
        compiler,
        "procedural2B://" + recipe.worldId + "/ancient_bark",
        bakedTextures[1]);

    scene::MaterialIndex groundMat = scene::kInvalidIndex;
    {
        SemanticMaterialSpec s{};
        s.name = "waldlichtung_moss_terrain";
        s.role = SemanticMaterialRole::PrimaryDielectric;
        s.roughnessFactor = 0.88f;
        s.baseColorTex = groundTex.baseColorTex;
        s.metallicRoughnessTex = groundTex.ormTex;
        s.normalTex = groundTex.normalTex;
        s.occlusionTex = groundTex.ormTex;
        groundMat = compiler.addSemanticMaterial(s);
    }

    scene::MaterialIndex barkMat = scene::kInvalidIndex;
    {
        SemanticMaterialSpec s{};
        s.name = "waldlichtung_ancient_bark";
        s.role = SemanticMaterialRole::PrimaryDielectric;
        s.roughnessFactor = 0.86f;
        s.baseColorTex = barkTex.baseColorTex;
        s.metallicRoughnessTex = barkTex.ormTex;
        s.normalTex = barkTex.normalTex;
        s.occlusionTex = barkTex.ormTex;
        barkMat = compiler.addSemanticMaterial(s);
    }

    scene::MaterialIndex canopyMat = scene::kInvalidIndex;
    {
        SemanticMaterialSpec s{};
        s.name = "waldlichtung_sunlit_canopy";
        s.role = SemanticMaterialRole::PrimaryDielectric;
        s.baseColorFactor = {0.18f, 0.44f, 0.20f, 1.0f};
        s.roughnessFactor = 0.64f;
        s.sheenColorFactor = {0.26f, 0.52f, 0.22f};
        s.sheenRoughnessFactor = 0.52f;
        canopyMat = compiler.addSemanticMaterial(s);
    }

    scene::MaterialIndex stoneMat = scene::kInvalidIndex;
    {
        SemanticMaterialSpec s{};
        s.name = "waldlichtung_granite_boulder";
        s.role = SemanticMaterialRole::PrimaryDielectric;
        s.baseColorFactor = {0.58f, 0.62f, 0.56f, 1.0f};
        s.roughnessFactor = 0.82f;
        s.baseColorTex = groundTex.baseColorTex;
        s.metallicRoughnessTex = groundTex.ormTex;
        s.normalTex = groundTex.normalTex;
        s.occlusionTex = groundTex.ormTex;
        stoneMat = compiler.addSemanticMaterial(s);
    }

    // Hero (`ExtendedPbr`): Bioluminescent Thin-Film Iridescent Forest Bell/Lotus Blossoms:
    scene::MaterialIndex bioBlossomMat = scene::kInvalidIndex;
    {
        SemanticMaterialSpec s{};
        s.name = "waldlichtung_bioluminescent_blossom";
        s.role = SemanticMaterialRole::HeroIridescent;
        s.baseColorFactor = {0.52f, 0.96f, 0.84f, 1.0f};
        s.roughnessFactor = 0.22f;
        s.emissiveFactor = form.emissivePrimary;
        s.emissiveStrength = 0.85f;
        s.iridescenceFactor = 0.92f;
        s.iridescenceIor = 1.36f;
        s.iridescenceThicknessMin = 180.0f;
        s.iridescenceThicknessMax = 480.0f;
        s.doubleSided = true;
        bioBlossomMat = compiler.addSemanticMaterial(s);
    }
    (void)bioBlossomMat;

    surfaces::LivingPhaseBankSpec mycSpec{};
    mycSpec.baseName = "forest_bioluminescent_mycelium";
    mycSpec.emissiveColor = form.emissivePrimary;
    mycSpec.baseStrength = 0.78f;
    mycSpec.pulseAmplitude = 0.88f;
    mycSpec.pulseFrequencyHz = 0.22f;
    mycSpec.solitonSpeed = 0.34f;
    const auto mycBank = surfaces::compileLivingPhaseBank(compiler, mycSpec);

    // 2. Ecological Glade Terrain Mesh:
    const float E = std::max(12.0f, recipe.domainHalfExtent);
    const std::uint32_t tSub = budget.highTessellation() ? 88u : 52u;
    auto terrainMesh = buildEcologicalTerrainMesh(
        "waldlichtung_valley_terrain",
        eco,
        {-E, recipe.centerZ - E},
        { E, recipe.centerZ + E},
        tSub);
    const auto terrainIdx = compiler.addMesh(std::move(terrainMesh));
    compiler.addObject("waldlichtung_terrain", terrainIdx, groundMat, math::mat4(1.0f), false);

    // 3. Bioluminescent *MyceliumNetwork* Anastomosis Root Veins Conformed to Terrain:
    {
        patterns::MyceliumNetworkParams mp{};
        mp.domainMin = {-E * 0.68f, recipe.centerZ - E * 0.68f};
        mp.domainMax = { E * 0.68f, recipe.centerZ + E * 0.68f};
        mp.embedOnXZPlane = true;
        mp.planeCoord = recipe.floorY;
        mp.sporeRootCount = 5u;
        mp.initialTipsPerSpore = 5u;
        mp.maxSteps = 44u;
        mp.stepLength = 0.32f;
        mp.tipRadius = 0.014f;
        mp.activeFraction = std::clamp(0.45f + 0.45f * rho, 0.30f, 1.0f);
        auto mycGraph = patterns::generateMyceliumNetwork(mp, rootSeed.child("forest_mycelium"));

        // Conform every hypha node onto the exact ecological terrain surface (+1.8 cm):
        for (auto& nd : mycGraph.nodes) {
            nd.position.y = eco.terrainElevation({nd.position.x, nd.position.z}) + 0.018f;
        }

        geometry::TubeSweepParams hyphaSweep{};
        hyphaSweep.name = "bioluminescent_mycelium_hyphae";
        hyphaSweep.radialSegments = 5u;
        hyphaSweep.splineSubdivisions = 2u;
        hyphaSweep.stampNormalizedArcLengthInUvY = true;
        auto mycMesh = geometry::sweepPatternGraph(mycGraph, hyphaSweep);
        const auto mycIdx = compiler.addMesh(std::move(mycMesh), false);
        compiler.addLivingObject(
            "forest_mycelium_network",
            mycIdx,
            mycBank.materials[0],
            mycBank.channels[0]);
    }

    // 4. Perimeter Ancient Space-Colonization Canopy Trees Framing the Clearing:
    std::vector<math::vec3> colonyLightAnchors;
    {
        // Build 2 distinct SpaceColonization tree archetypes + instanced canopy crowns:
        scene::MeshIndex treeWoodIdx[2]{scene::kInvalidIndex, scene::kInvalidIndex};
        std::vector<math::vec3> treeTipOffsets[2];

        for (int t = 0; t < 2; ++t) {
            patterns::SpaceColonizationParams sc{};
            sc.rootPositions = {{0.0f, 0.0f, 0.0f}};
            sc.attractorMin = {-2.6f, 2.4f, -2.6f};
            sc.attractorMax = { 2.6f, 6.8f,  2.6f};
            sc.maxAttractors = budget.highTessellation() ? 140u : 72u;
            sc.activeFraction = 1.0f;
            sc.influenceRadius = 2.1f;
            sc.killRadius = 0.46f;
            sc.stepLength = 0.38f;
            sc.maxIterations = 28u;
            sc.tipRadius = 0.032f;
            sc.maxRootRadius = 0.36f;
            const auto treeGraph = patterns::generateSpaceColonization(
                sc, rootSeed.child("canopy_tree_proto_" + std::to_string(t)));

            geometry::TubeSweepParams sweep{};
            sweep.name = "ancient_tree_wood_" + std::to_string(t);
            sweep.radialSegments = budget.splineRadialSegmentsPrimary;
            sweep.splineSubdivisions = 2u;
            sweep.rootFlareScale = 0.55f;
            sweep.fluteLobeCount = 6u;
            sweep.fluteAmplitude = 0.20f;
            treeWoodIdx[t] = compiler.addMesh(geometry::sweepPatternGraph(treeGraph, sweep), false);

            std::uint32_t tipOrdinal = 0u;
            for (const auto& nd : treeGraph.nodes) {
                if (nd.kind == math2B::PatternNodeKind::Tip) {
                    if ((tipOrdinal++ % 3u) == 0u) {
                        treeTipOffsets[t].push_back(nd.position);
                    }
                }
            }
        }

        auto crownCluster = geometry::buildZenBoulderMesh(
            "forest_canopy_cluster", {1.18f, 0.62f, 1.12f}, 7u, 11u,
            rootSeed.child("canopy_cluster_mesh"));
        const auto crownIdx = compiler.addMesh(std::move(crownCluster), false);

        geometry::SpatialInstancePacker woodPackers[2];
        geometry::SpatialInstancePacker crownPacker;

        SeedStream treeRng = rootSeed.child("tree_ring").stream();
        const SeedTree treeRank = rootSeed.child("tree_rank");
        const float activeFrac = std::clamp(rho / 1.6f, 0.35f, 1.0f);
        constexpr std::uint32_t kMaxCandidateTrees = 18u;

        for (std::uint32_t i = 0; i < kMaxCandidateTrees; ++i) {
            const float az = (static_cast<float>(i) / static_cast<float>(kMaxCandidateTrees)) *
                             2.0f * std::numbers::pi_v<float> + treeRng.range(-0.12f, 0.12f);
            const float rad = treeRng.range(recipe.clearingInnerRadius + 2.4f, E - 1.6f);
            const float yaw = treeRng.range(0.0f, 2.0f * std::numbers::pi_v<float>);
            const float sc = treeRng.range(0.82f, 1.24f);
            const int proto = static_cast<int>(i % 2u);

            if (treeRank.densityRank(i) > activeFrac) continue;
            const math::vec2 xz{rad * std::cos(az), recipe.centerZ + rad * std::sin(az)};
            if (eco.clearingOpenness(xz) > 0.42f) continue;

            const math::vec3 basePos{xz.x, eco.terrainElevation(xz) - 0.12f, xz.y};
            math::mat4 xf = glm::translate(math::mat4(1.0f), basePos);
            xf = glm::rotate(xf, yaw, math::vec3(0.0f, 1.0f, 0.0f));
            xf = glm::scale(xf, math::vec3(sc));
            woodPackers[proto].addInstance(xf);

            for (const auto& tip : treeTipOffsets[proto]) {
                crownPacker.addInstance(glm::translate(xf, tip));
            }
        }

        for (int t = 0; t < 2; ++t) {
            (void)woodPackers[t].emitIntoCompiler(
                compiler, "ancient_canopy_trunks_" + std::to_string(t),
                treeWoodIdx[t], barkMat, 14.0f, true, false);
        }
        (void)crownPacker.emitIntoCompiler(
            compiler, "ancient_canopy_foliage", crownIdx, canopyMat, 14.0f, true, true);
    }

    // 5. Ecotone Mossy Boulders, Bamboo Edge Groves & Bioluminescent Blossom Colonies:
    std::vector<math::vec3> floralAnchors;
    std::vector<math::vec3> bambooAnchors;
    {
        auto boulderProto = geometry::buildZenBoulderMesh(
            "forest_moss_boulder", {1.0f, 1.0f, 1.0f}, 11u, 16u,
            rootSeed.child("forest_boulder_proto"));
        const auto boulderIdx = compiler.addMesh(std::move(boulderProto), false);
        geometry::SpatialInstancePacker boulderPacker;

        SeedStream bRng = rootSeed.child("ecotone_boulders").stream();
        const SeedTree bRank = rootSeed.child("ecotone_rank");
        const float activeFrac = std::clamp(rho / 1.6f, 0.30f, 1.0f);

        for (std::uint32_t i = 0; i < 18u; ++i) {
            const float az = bRng.range(0.0f, 2.0f * std::numbers::pi_v<float>);
            const float rad = bRng.range(recipe.clearingInnerRadius + 0.5f, recipe.clearingInnerRadius + 5.8f);
            const math::vec3 radii{bRng.range(0.42f, 0.88f), bRng.range(0.32f, 0.64f), bRng.range(0.38f, 0.82f)};
            const float yaw = bRng.range(0.0f, 2.0f * std::numbers::pi_v<float>);

            if (bRank.densityRank(i) > activeFrac) continue;
            const math::vec2 xz{rad * std::cos(az), recipe.centerZ + rad * std::sin(az)};
            const math::vec3 pos{xz.x, eco.terrainElevation(xz) - 0.06f, xz.y};
            if (keepout != nullptr && keepout->signedClearance(pos) < radii.x + 0.35f) continue;

            math::mat4 xf = glm::translate(math::mat4(1.0f), pos);
            xf = glm::rotate(xf, yaw, math::vec3(0.0f, 1.0f, 0.0f));
            xf = glm::scale(xf, radii);
            boulderPacker.addInstance(xf);

            const math::vec3 crest = pos + math::vec3(0.0f, radii.y * 0.56f, 0.0f);
            floralAnchors.push_back(crest);
            colonyLightAnchors.push_back(crest + math::vec3(0.0f, 0.28f, 0.0f));
            if (i % 4u == 0u) {
                bambooAnchors.push_back(pos + math::vec3(radii.x + 0.65f, 0.0f, 0.0f));
            }
        }
        (void)boulderPacker.emitIntoCompiler(
            compiler, "waldlichtung_boulders", boulderIdx, stoneMat, 14.0f);
    }

#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
    if (!floralAnchors.empty()) {
        botany::FloralMossParams fm{};
        fm.featureDensity = rho;
        fm.maxBlossomsPerAnchor = budget.highTessellation() ? 5u : 3u;
        fm.maxFernsPerAnchor = budget.highTessellation() ? 6u : 4u;
        fm.iridescentBlossomMaterial = bioBlossomMat;
        botany::synthesizeBoulderMossAndBlossoms(
            compiler, floralAnchors, fm, rootSeed.child("forest_floral_moss"));
    }
    if (!bambooAnchors.empty()) {
        botany::BambooGroveParams bg{};
        bg.culmHeight = 4.8f;
        bg.maxCulmsPerPocket = budget.highTessellation() ? 6u : 4u;
        bg.featureDensity = rho * 0.85f;
        botany::synthesizeBambooGroves(
            compiler, bambooAnchors, bg, rootSeed.child("forest_bamboo_edge"));
    }
#endif

    // 6. Sun-Dappled Emerald Forest Atmosphere & Bioluminescent Colony Lights:
    pbr::Atmosphere atmo{};
    atmo.zenithTint = {0.14f, 0.32f, 0.56f};
    atmo.horizonTint = {0.48f, 0.68f, 0.64f};
    atmo.groundTint = {0.08f, 0.14f, 0.09f};
    atmo.worldRadiance = 0.72f;
    compiler.setAtmosphere(atmo);

    pbr::LightDescriptor sunShaftKey{};
    sunShaftKey.kind = pbr::LightKind::Directional;
    sunShaftKey.positionOrDirection = glm::normalize(math::vec3(-0.34f, -0.86f, 0.38f));
    sunShaftKey.color = {1.04f, 0.98f, 0.84f};
    sunShaftKey.radiance = 3.0f;
    sunShaftKey.castsShadow = (budget.tier == PerformanceTier::High);
    compiler.addPunctualLight(sunShaftKey);

    if (budget.emitClusteredPunctualLights) {
        std::uint32_t emitted = 0u;
        for (const auto& anchor : colonyLightAnchors) {
            if (emitted >= budget.maxPunctualLights) break;
            pbr::LightDescriptor pt{};
            pt.kind = pbr::LightKind::Point;
            pt.positionOrDirection = anchor;
            pt.color = form.emissivePrimary;
            pt.radiance = 4.6f;
            pt.rangeMeters = 5.2f;
            pt.falloffExponent = 2.0f;
            compiler.addPunctualLight(pt);
            ++emitted;
        }
    }

    return compiler.finalize(keepout);
}

} // namespace mgfx::procedural2B::worlds
