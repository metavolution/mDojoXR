#include "mgfx/procedural2B/worlds/RetroHangarTempleWorld.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/procedural2B/Proc2BConfig.h"
#include "mgfx/procedural2B/core/QualityBudgetMatrix.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/environment/ArchitecturalGrammar.h"
#include "mgfx/procedural2B/geometry/InstancingPacker.h"
#include "mgfx/procedural2B/geometry/ReliefExtruder.h"
#include "mgfx/procedural2B/patterns/CircuitRouter.h"
#include "mgfx/procedural2B/patterns/HoneycombVoronoi.h"
#include "mgfx/procedural2B/surfaces/LivingMaterialCompiler.h"
#include "mgfx/procedural2B/surfaces/PatternTextureBaker.h"
#include "mgfx/procedural2B/surfaces/SurfaceBakeCache.h"
#include "mgfx/procedural2B/worlds/FormLanguage.h"
#include "mgfx/procedural2B/environment/StarfieldNebula2B.h"

#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
#include "mgfx/procedural2B/botany/BonsaiSynthesizer.h"
#endif

namespace mgfx::procedural2B::worlds {

namespace {

void appendVec3ToKey(surfaces::SurfaceBakeKeyBuilder& key, const math::vec3& v) {
    key.scalar(v.x);
    key.scalar(v.y);
    key.scalar(v.z);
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

struct CachedHangarBakeEntry {
    std::optional<std::vector<std::uint8_t>> key;
    std::function<surfaces::SurfaceFieldEvaluator()> makeEvaluator;
    surfaces::TextureBakeParams params{};
};

std::vector<surfaces::BakedTextureSet> bakeCachedHangarTextures(
    std::span<CachedHangarBakeEntry> entries,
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

CompiledWorld compileRetroHangarTempleWorld(
    const RetroHangarTempleRecipe& recipe,
    const ISpatialKeepoutField* keepout,
    core::TaskGraph* optionalTaskGraph) {
    ResolvedProc2BBudget budget = resolveQualityBudget(recipe.tier, recipe.featureDensity);
    if (recipe.mobileDirectBudget || recipe.mobileMediumBudget) {
        applyMobileDirectProc2BBudget(
            budget, recipe.allowSelectiveUnlit, recipe.mobileMediumBudget);
    }
    const SeedTree rootSeed(recipe.masterSeed);
    SceneCompiler compiler(recipe.worldId, recipe.masterSeed, budget);

    const FormLanguageVector form = presets::retroSpaceshipHangar();
    const float rho = budget.clampedDensity;

    // 1. Technical Octilinear Bus Bulkhead & Honeycomb Hull Textures:
    patterns::CircuitRouterParams bulkheadBus{};
    bulkheadBus.symmetry = patterns::CircuitSymmetryMode::BilateralX;
    bulkheadBus.busBundleCount = 9u;
    bulkheadBus.lanesPerBundle = 4u;
    bulkheadBus.activeFraction = std::clamp(0.60f + 0.35f * rho, 0.35f, 1.0f);
    const auto bulkheadGraph = patterns::generateCircuitPattern(
        bulkheadBus, rootSeed.child("bulkhead_circuit"));

    patterns::HoneycombVoronoiParams hexGrid{};
    hexGrid.mode = patterns::CellularPatternMode::AxialHoneycomb;
    hexGrid.hexRadius = 0.20f;
    hexGrid.ribHalfWidth = 0.018f;
    const auto hexField = patterns::generateHoneycombVoronoi(
        hexGrid, rootSeed.child("hull_hex_grid"));

    surfaces::TextureBakeParams hullBake{};
    hullBake.width = budget.baseTileResolution;
    hullBake.height = budget.baseTileResolution;
    hullBake.bakeNormalAndOrm = true;
    hullBake.retainEmissiveInBaseColorAlpha = budget.selectiveUnlitArchitecture;

    surfaces::SurfaceBakeKeyBuilder hullKey;
    hullKey.text("retro-hangar-hull-v1");
    hullKey.u64(rootSeed.child("bulkhead_circuit").key());
    hullKey.u64(rootSeed.child("tex_hull").key());
    hullKey.scalar(bulkheadBus.activeFraction);
    appendVec3ToKey(hullKey, form.timberPrimary);
    appendVec3ToKey(hullKey, form.timberDark);
    appendVec3ToKey(hullKey, form.emissivePrimary);
    appendBakeParamsToKey(hullKey, hullBake);

    surfaces::TextureBakeParams shieldBake = hullBake;
    shieldBake.bakeNormalAndOrm = !budget.selectiveUnlitArchitecture;
    shieldBake.retainEmissiveInBaseColorAlpha = false;

    surfaces::SurfaceBakeKeyBuilder shieldKey;
    shieldKey.text("retro-hangar-shield-v1");
    shieldKey.u64(rootSeed.child("hull_hex_grid").key());
    shieldKey.scalar(hexGrid.hexRadius);
    shieldKey.scalar(hexGrid.ribHalfWidth);
    appendVec3ToKey(shieldKey, form.timberDark);
    appendVec3ToKey(shieldKey, form.emissiveSecondary);
    appendBakeParamsToKey(shieldKey, shieldBake);

    std::array<CachedHangarBakeEntry, 2> bakeEntries{{
        {
            .key = std::move(hullKey).finish(),
            .makeEvaluator = [&]() {
                return surfaces::makeTimberWithInlayEvaluator(
                    form.timberPrimary, form.timberDark, form.emissivePrimary,
                    rootSeed.child("tex_hull"), &bulkheadGraph);
            },
            .params = hullBake,
        },
        {
            .key = std::move(shieldKey).finish(),
            .makeEvaluator = [&]() {
                return surfaces::makeKumikoScreenEvaluator(
                    hexField, form.timberDark, form.emissiveSecondary, 0.52f);
            },
            .params = shieldBake,
        },
    }};
    const auto bakedTextures = bakeCachedHangarTextures(bakeEntries, optionalTaskGraph);

    const auto hullTex = surfaces::registerBakedTextures(
        compiler,
        "procedural2B://" + recipe.worldId + "/hull_bulkhead",
        bakedTextures[0]);

    const auto shieldTex = surfaces::registerBakedTextures(
        compiler,
        "procedural2B://" + recipe.worldId + "/hex_viewport",
        bakedTextures[1]);

    environment::ArchitecturalMaterialSet archMats{};
    {
        SemanticMaterialSpec s{};
        s.name = "hangar_pcb_bulkhead";
        s.role = SemanticMaterialRole::ArchitecturalBackdrop;
        s.metallicFactor = 0.58f;
        s.roughnessFactor = 0.34f;
        s.emissiveFactor = form.emissivePrimary;
        s.emissiveStrength = 0.95f;
        s.baseColorTex = hullTex.baseColorTex;
        if (!budget.selectiveUnlitArchitecture) {
            s.metallicRoughnessTex = hullTex.ormTex;
            s.normalTex = hullTex.normalTex;
            s.occlusionTex = hullTex.ormTex;
        }
        archMats.backdropWallPanel = compiler.addSemanticMaterial(s);
    }
    {
        SemanticMaterialSpec s{};
        s.name = "hangar_flight_deck_plating";
        s.role = SemanticMaterialRole::PrimaryDielectric;
        s.baseColorFactor = {0.72f, 0.76f, 0.82f, 1.0f};
        s.metallicFactor = 0.42f;
        s.roughnessFactor = 0.32f;
        s.emissiveFactor = form.emissiveSecondary;
        s.emissiveStrength = 0.45f;
        s.baseColorTex = hullTex.baseColorTex;
        s.metallicRoughnessTex = hullTex.ormTex;
        s.normalTex = hullTex.normalTex;
        s.occlusionTex = hullTex.ormTex;
        archMats.deckFloor = compiler.addSemanticMaterial(s);
    }
    {
        SemanticMaterialSpec s{};
        s.name = "hangar_hex_alcove_bay";
        s.role = SemanticMaterialRole::ArchitecturalBackdrop;
        s.emissiveFactor = form.emissiveSecondary;
        s.emissiveStrength = 0.88f;
        s.baseColorTex = shieldTex.baseColorTex;
        if (!budget.selectiveUnlitArchitecture) {
            s.metallicRoughnessTex = shieldTex.ormTex;
            s.normalTex = shieldTex.normalTex;
            s.occlusionTex = shieldTex.ormTex;
        }
        archMats.kumikoScreen = compiler.addSemanticMaterial(s);
    }
    {
        SemanticMaterialSpec s{};
        s.name = "hangar_structural_gantry";
        s.role = SemanticMaterialRole::PrimaryDielectric;
        s.baseColorFactor = {0.30f, 0.33f, 0.38f, 1.0f};
        s.metallicFactor = 0.72f;
        s.roughnessFactor = 0.38f;
        archMats.structuralTimberOrMetal = compiler.addSemanticMaterial(s);
    }
    archMats.stoneCurbAndPlinth = archMats.structuralTimberOrMetal;

    // Hero #1 (`ExtendedPbr`): Anisotropic Brushed Titanium Portal Frame:
    {
        SemanticMaterialSpec s{};
        s.name = "hangar_anisotropic_titanium_arch";
        s.role = SemanticMaterialRole::HeroCoatOrMetal;
        s.baseColorFactor = {0.76f, 0.80f, 0.86f, 1.0f};
        s.metallicFactor = 0.92f;
        s.roughnessFactor = 0.22f;
        s.clearcoat = 0.65f;
        s.clearcoatRoughness = 0.08f;
        s.anisotropyStrength = 0.72f;
        archMats.heroLacquerTorii = compiler.addSemanticMaterial(s);
    }

    surfaces::LivingPhaseBankSpec chevronSpec{};
    chevronSpec.baseName = "hangar_magshield_conduit";
    chevronSpec.emissiveColor = form.emissiveSecondary; // crisp starship cyan!
    chevronSpec.baseStrength = 0.95f;
    chevronSpec.pulseAmplitude = 0.80f;
    chevronSpec.pulseFrequencyHz = 0.36f;
    chevronSpec.solitonSpeed = 0.55f;
    archMats.livingConduitBank = surfaces::compileLivingPhaseBank(compiler, chevronSpec);
    archMats.hasLivingConduits = true;

    surfaces::SculpturalLightRig baseRig{};
    baseRig.skyIrradiance = {0.22f, 0.34f, 0.56f};
    baseRig.groundIrradiance = {0.14f, 0.16f, 0.20f};
    baseRig.keyDirection = glm::normalize(math::vec3(0.18f, 0.52f, -0.83f));
    baseRig.keyColor = {0.76f, 0.88f, 1.06f};

    environment::ArchitecturalGrammarParams archParams{};
    archParams.floorY = recipe.floorY;
    archParams.ceilingHeight = recipe.ceilingHeight;
    archParams.centerZ = recipe.centerZ;
    archParams.deckHalfWidthX = 4.8f;
    archParams.deckHalfDepthZ = 7.2f;
    archParams.deckInnerCutoutHalfExtentXZ = recipe.deckInnerCutoutHalfExtentXZ;
    archParams.hallHalfWidthX = recipe.hallHalfWidthX;
    archParams.hallHalfDepthZ = recipe.hallHalfDepthZ;
    archParams.sideBayCount = 6u;
    archParams.openFrontHangarPortal = true; // Open -Z magnetic shield vista to deep space!
    archParams.cantedButtressTilt = 0.14f;
    archParams.circuitReliefAmount = 0.88f;

    const auto archOut = environment::synthesizeSanctuaryArchitecture(
        compiler, archParams, archMats, baseRig, rootSeed.child("hangar_arch"), keepout);

    // 2. Magnetic Forcefield Containment Portal Frame & Landing Approach Chevrons:
    {
        const float portalZ = recipe.centerZ - recipe.hallHalfDepthZ + 0.45f;
        const float portalW = recipe.hallHalfWidthX * 0.82f;
        const float portalH = recipe.ceilingHeight * 0.86f;

        auto frameMesh = geometry::buildArchitecturalBox(
            "magshield_top_beam", {portalW, 0.22f, 0.28f},
            {0.0f, recipe.floorY + portalH, portalZ});
        geometry::appendMeshTransformed(
            frameMesh,
            geometry::buildArchitecturalBox(
                "magshield_left_pylon", {0.26f, portalH * 0.5f, 0.32f},
                {-portalW, recipe.floorY + portalH * 0.5f, portalZ}));
        geometry::appendMeshTransformed(
            frameMesh,
            geometry::buildArchitecturalBox(
                "magshield_right_pylon", {0.26f, portalH * 0.5f, 0.32f},
                { portalW, recipe.floorY + portalH * 0.5f, portalZ}));
        const auto frameIdx = compiler.addMesh(std::move(frameMesh));
        compiler.addObject("hangar_magshield_portal_frame", frameIdx, archMats.heroLacquerTorii);

        // Glowing approach guide bars along the sunken side flight channels:
        const auto guideBarIdx = compiler.addMesh(
            geometry::buildArchitecturalBox("flight_guide_chevron", {0.08f, 0.04f, 0.55f}), false);
        for (std::uint32_t phase = 0; phase < 4u; ++phase) {
            std::vector<math::mat4> xfs;
            for (std::uint32_t k = phase; k < 12u; k += 4u) {
                const float z = (recipe.centerZ + archParams.deckHalfDepthZ) - static_cast<float>(k) * 1.15f;
                for (float side : {-1.0f, 1.0f}) {
                    xfs.push_back(glm::translate(
                        math::mat4(1.0f),
                        {side * (archParams.deckHalfWidthX + 0.38f), recipe.floorY + 0.04f, z}));
                }
            }
            if (!xfs.empty()) {
                compiler.addLivingObject(
                    "hangar_approach_guides_" + std::to_string(phase),
                    guideBarIdx,
                    archMats.livingConduitBank.materials[phase],
                    archMats.livingConduitBank.channels[phase],
                    math::mat4(1.0f),
                    std::move(xfs));
            }
        }
    }

    // 3. Botanical Zen Sanctuary Alcoves inside the Starship Hangar (Biodome Bonsai Pods):
#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
    {
        const auto barkMat = compiler.addSemanticMaterial(SemanticMaterialSpec{
            .name = "biodome_bonsai_bark",
            .role = SemanticMaterialRole::PrimaryDielectric,
            .baseColorFactor = {0.34f, 0.24f, 0.16f, 1.0f},
            .roughnessFactor = 0.82f,
        });
        const auto foliageMat = compiler.addSemanticMaterial(SemanticMaterialSpec{
            .name = "biodome_bonsai_foliage",
            .role = SemanticMaterialRole::PrimaryDielectric,
            .baseColorFactor = {0.18f, 0.44f, 0.24f, 1.0f},
            .roughnessFactor = 0.62f,
        });
        SemanticMaterialSpec blSpec{};
        blSpec.name = "biodome_iridescent_blossom";
        blSpec.role = SemanticMaterialRole::HeroIridescent;
        blSpec.baseColorFactor = {0.72f, 0.92f, 1.0f, 1.0f};
        blSpec.roughnessFactor = 0.22f;
        blSpec.emissiveFactor = {0.20f, 0.55f, 0.68f};
        blSpec.emissiveStrength = 0.48f;
        blSpec.iridescenceFactor = 0.90f;
        blSpec.doubleSided = true;
        const auto blossomMat = compiler.addSemanticMaterial(blSpec);

        std::uint32_t podIdx = 0u;
        for (const auto& anchor : archOut.botanicalAnchors) {
            if (!anchor.isHeroPedestal) continue;
            if (keepout != nullptr && keepout->signedClearance(anchor.position) < 0.45f) continue;
            botany::BonsaiParams bp{};
            bp.height = 1.45f;
            bp.crownRadius = 0.95f;
            bp.featureDensity = rho * 0.85f;
            botany::synthesizeHeroBonsai(
                compiler,
                "hangar_biodome_bonsai_" + std::to_string(podIdx),
                anchor.position,
                anchor.facingYawRadians,
                bp,
                {barkMat, foliageMat, blossomMat},
                rootSeed.child("biodome_bonsai_" + std::to_string(podIdx)));
            ++podIdx;
        }
    }
#endif

    // 4. Live Procedural Galactic Starfield & Curl-Filament Nebula Outside the Open Portal:
    environment::StarfieldNebulaParams spaceParams{};
    spaceParams.maxStars = budget.highTessellation() ? 1100u
        : (budget.mobileMediumGeometry ? 780u : 520u);
    spaceParams.nebulaRibbonCount = budget.highTessellation() ? 8u
        : (budget.mobileMediumGeometry ? 6u : 5u);
    spaceParams.domeRadius = 68.0f;
    spaceParams.featureDensity = rho;
    spaceParams.centerOffset = {0.0f, recipe.floorY + 2.0f, recipe.centerZ - 14.0f};
    spaceParams.hemisphereFrontOnly = true;
    environment::synthesizeStarfieldAndNebula2B(compiler, spaceParams, rootSeed.child("deep_space"));

    // 5. Deep-Space Hangar Atmosphere & Lighting:
    pbr::Atmosphere atmo{};
    atmo.zenithTint = {0.015f, 0.025f, 0.055f};
    atmo.horizonTint = {0.05f, 0.11f, 0.22f};
    atmo.groundTint = {0.03f, 0.04f, 0.06f};
    atmo.worldRadiance = 0.48f;
    compiler.setAtmosphere(atmo);

    pbr::LightDescriptor starlightKey{};
    starlightKey.kind = pbr::LightKind::Directional;
    starlightKey.positionOrDirection = glm::normalize(math::vec3(-0.18f, -0.52f, 0.83f));
    starlightKey.color = {0.82f, 0.92f, 1.08f};
    starlightKey.radiance = 2.4f;
    starlightKey.castsShadow = (budget.tier == PerformanceTier::High);
    compiler.addPunctualLight(starlightKey);

    if (budget.emitClusteredPunctualLights) {
        std::uint32_t emitted = 0u;
        for (std::size_t i = 0; i < archOut.emitters.size() && emitted < budget.maxPunctualLights; i += 2u) {
            const auto& em = archOut.emitters[i];
            pbr::LightDescriptor pt{};
            pt.kind = pbr::LightKind::Point;
            pt.positionOrDirection = em.position;
            pt.color = (i % 4u == 0u) ? form.emissivePrimary : form.emissiveSecondary;
            pt.radiance = 6.0f;
            pt.rangeMeters = 6.5f;
            pt.falloffExponent = 2.0f;
            compiler.addPunctualLight(pt);
            ++emitted;
        }
    }

    return compiler.finalize(keepout);
}

} // namespace mgfx::procedural2B::worlds
