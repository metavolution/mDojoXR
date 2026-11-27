#include "mgfx/procedural2B/worlds/BioCyberTempleWorld.h"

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
#include "mgfx/procedural2B/environment/ArchitecturalGrammar.h"
#include "mgfx/procedural2B/geometry/InstancingPacker.h"
#include "mgfx/procedural2B/geometry/ReliefExtruder.h"
#include "mgfx/procedural2B/patterns/CircuitRouter.h"
#include "mgfx/procedural2B/patterns/MyceliumNetwork.h"
#include "mgfx/procedural2B/surfaces/LivingMaterialCompiler.h"
#include "mgfx/procedural2B/surfaces/PatternTextureBaker.h"
#include "mgfx/procedural2B/surfaces/SurfaceBakeCache.h"
#include "mgfx/procedural2B/worlds/FormLanguage.h"
#include "mgfx/procedural2B/worlds/ZenBotanicalDojoWorld.h"

namespace mgfx::procedural2B::worlds {

namespace {

// Builds a faceted octahedron crystal core for levitating Jedi/Sith Holocrons.
scene::MeshData buildHolocronOctahedronMesh(const std::string& name, float halfSize) {
    scene::MeshData m{};
    m.name = name;

    const math::vec3 top{0.0f, halfSize * 1.32f, 0.0f};
    const math::vec3 bot{0.0f, -halfSize * 1.32f, 0.0f};
    const math::vec3 eq[4] = {
        { halfSize, 0.0f,  0.0f},
        { 0.0f,     0.0f,  halfSize},
        {-halfSize, 0.0f,  0.0f},
        { 0.0f,     0.0f, -halfSize},
    };

    const auto addTri = [&](const math::vec3& a, const math::vec3& b, const math::vec3& c) {
        const math::vec3 n = glm::normalize(glm::cross(b - a, c - a));
        const math::vec3 t = glm::normalize(b - a);
        const auto base = static_cast<std::uint32_t>(m.vertices.size());
        m.vertices.push_back(scene::Vertex{a, n, {0.5f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, {t.x, t.y, t.z, 1.0f}});
        m.vertices.push_back(scene::Vertex{b, n, {0.0f, 0.0f}, {0.9f, 0.94f, 1.0f, 1.0f}, {t.x, t.y, t.z, 1.0f}});
        m.vertices.push_back(scene::Vertex{c, n, {1.0f, 0.0f}, {0.9f, 0.94f, 1.0f, 1.0f}, {t.x, t.y, t.z, 1.0f}});
        m.indices.insert(m.indices.end(), {base + 0u, base + 1u, base + 2u});
    };

    for (int i = 0; i < 4; ++i) {
        const int nxt = (i + 1) % 4;
        addTri(top, eq[nxt], eq[i]);
        addTri(bot, eq[i], eq[nxt]);
    }
    return m;
}

// Builds an openwork metallic/obsidian geometric cage framing the Holocron core.
scene::MeshData buildHolocronCageMesh(const std::string& name, float r, float barHalf) {
    scene::MeshData m{};
    m.name = name;
    // 3 mutually orthogonal equatorial frame rings:
    const math::vec3 dims[12] = {
        {r, barHalf, barHalf}, {r, barHalf, barHalf}, {barHalf, barHalf, r}, {barHalf, barHalf, r},
        {r, barHalf, barHalf}, {r, barHalf, barHalf}, {barHalf, r, barHalf}, {barHalf, r, barHalf},
        {barHalf, r, barHalf}, {barHalf, r, barHalf}, {barHalf, barHalf, r}, {barHalf, barHalf, r},
    };
    const math::vec3 offs[12] = {
        {0, 0, -r}, {0, 0,  r}, {-r, 0, 0}, { r, 0, 0},
        {0, -r, 0}, {0,  r, 0}, {-r, 0, 0}, { r, 0, 0},
        {0, 0, -r}, {0, 0,  r}, {0, -r, 0}, {0,  r, 0},
    };
    for (int i = 0; i < 12; ++i) {
        const auto bar = geometry::buildArchitecturalBox("cage_bar", dims[i], offs[i], 1.0f);
        geometry::appendMeshTransformed(m, bar);
    }
    return m;
}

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

struct CachedBioCyberBakeEntry {
    std::optional<std::vector<std::uint8_t>> key;
    std::function<surfaces::SurfaceFieldEvaluator()> makeEvaluator;
    surfaces::TextureBakeParams params{};
};

std::vector<surfaces::BakedTextureSet> bakeCachedBioCyberTextures(
    std::span<CachedBioCyberBakeEntry> entries,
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

CompiledWorld compileBioCyberTempleWorld(
    const BioCyberTempleRecipe& recipe,
    const ISpatialKeepoutField* keepout,
    core::TaskGraph* optionalTaskGraph) {
    const float dark = std::clamp(recipe.darkSideAlignment, 0.0f, 1.0f);
    const FormLanguageVector form = lerpFormLanguage(
        presets::jediShaolinSanctum(),
        presets::sithObsidianTemple(),
        dark);

    // 1. Synthesize Base Sanctuary Architecture, Sunken Garden & Bio-Botany via ZenBotanicalDojoRecipe
    //    Wait — to enrich BioCyberTempleWorld with dedicated levitating Holocrons, D4 mandala altar
    //    seals, and canted obsidian/gold monoliths in ONE unified SceneCompiler transaction,
    //    we build directly on a single SceneCompiler!
    const ResolvedProc2BBudget budget = resolveQualityBudget(recipe.tier, recipe.featureDensity);
    const SeedTree rootSeed(recipe.masterSeed);
    SceneCompiler compiler(recipe.worldId, recipe.masterSeed, budget);
    const float rho = budget.clampedDensity;

    // 8-fold D4 Mandala Circuit Graph for sacred temple walls, floor seal & monoliths:
    patterns::CircuitRouterParams mandalaParams{};
    mandalaParams.symmetry = patterns::CircuitSymmetryMode::MandalaD4;
    mandalaParams.busBundleCount = 8u;
    mandalaParams.lanesPerBundle = 3u;
    mandalaParams.activeFraction = std::clamp(0.55f + 0.35f * rho, 0.35f, 1.0f);
    mandalaParams.includeCentralCoreRing = true;
    const auto mandalaCircuit = patterns::generateCircuitPattern(
        mandalaParams, rootSeed.child("mandala_circuit"));

    patterns::MyceliumNetworkParams bioVeinParams{};
    bioVeinParams.sporeRootCount = 4u;
    bioVeinParams.initialTipsPerSpore = 5u;
    bioVeinParams.maxSteps = 38u;
    bioVeinParams.activeFraction = std::clamp(0.45f * (1.0f - 0.65f * dark) * rho, 0.15f, 1.0f);
    const auto bioVeins = patterns::generateMyceliumNetwork(
        bioVeinParams, rootSeed.child("bio_veins"));

    patterns::HoneycombVoronoiParams screenPattern{};
    screenPattern.mode = (dark > 0.55f)
        ? patterns::CellularPatternMode::KumikoKikko
        : patterns::CellularPatternMode::KumikoAsanoha;
    screenPattern.hexRadius = 0.22f;
    screenPattern.ribHalfWidth = 0.016f;
    const auto kumikoField = patterns::generateHoneycombVoronoi(
        screenPattern, rootSeed.child("temple_screen"));

    surfaces::TextureBakeParams tileBake{};
    tileBake.width = budget.baseTileResolution;
    tileBake.height = budget.baseTileResolution;
    tileBake.bakeNormalAndOrm = true;

    surfaces::TextureBakeParams backdropBake = tileBake;
    backdropBake.bakeNormalAndOrm = !budget.selectiveUnlitArchitecture;
    backdropBake.retainEmissiveInBaseColorAlpha = budget.selectiveUnlitArchitecture;

    surfaces::SurfaceBakeKeyBuilder wallKey;
    wallKey.text("biocyber-wall-v1");
    appendVec3ToKey(wallKey, form.timberPrimary);
    appendVec3ToKey(wallKey, form.timberDark);
    appendVec3ToKey(wallKey, form.emissivePrimary);
    wallKey.u64(rootSeed.child("mandala_circuit").key());
    wallKey.scalar(mandalaParams.activeFraction);
    wallKey.u64(rootSeed.child("tex_wall").key());
    appendBakeParamsToKey(wallKey, backdropBake);

    const bool useBioVeins = (dark < 0.45f);
    surfaces::SurfaceBakeKeyBuilder deckKey;
    deckKey.text("biocyber-deck-v1");
    appendVec3ToKey(deckKey, form.stonePrimary * 0.85f);
    appendVec3ToKey(deckKey, form.timberDark);
    appendVec3ToKey(deckKey, form.emissivePrimary);
    deckKey.u64(rootSeed.child("tex_deck").key());
    deckKey.boolean(useBioVeins);
    if (useBioVeins) {
        deckKey.u64(rootSeed.child("bio_veins").key());
        deckKey.scalar(bioVeinParams.activeFraction);
    } else {
        deckKey.u64(rootSeed.child("mandala_circuit").key());
        deckKey.scalar(mandalaParams.activeFraction);
    }
    appendBakeParamsToKey(deckKey, tileBake);

    surfaces::SurfaceBakeKeyBuilder screenKey;
    screenKey.text("biocyber-screen-v1");
    screenKey.u32(static_cast<std::uint32_t>(screenPattern.mode));
    screenKey.scalar(screenPattern.hexRadius);
    screenKey.scalar(screenPattern.ribHalfWidth);
    screenKey.u64(rootSeed.child("temple_screen").key());
    appendVec3ToKey(screenKey, form.timberDark);
    appendVec3ToKey(screenKey, form.emissiveSecondary);
    screenKey.scalar(0.55f + 0.35f * form.sacredLuminance);
    appendBakeParamsToKey(screenKey, backdropBake);

    std::array<CachedBioCyberBakeEntry, 3> bakeEntries{{
        {
            .key = std::move(wallKey).finish(),
            .makeEvaluator = [&]() {
                return surfaces::makeTimberWithInlayEvaluator(
                    form.timberPrimary, form.timberDark, form.emissivePrimary,
                    rootSeed.child("tex_wall"), &mandalaCircuit);
            },
            .params = backdropBake,
        },
        {
            .key = std::move(deckKey).finish(),
            .makeEvaluator = [&]() {
                return surfaces::makeTimberWithInlayEvaluator(
                    form.stonePrimary * 0.85f, form.timberDark, form.emissivePrimary,
                    rootSeed.child("tex_deck"),
                    useBioVeins ? &bioVeins : &mandalaCircuit,
                    {-1.0f, -1.0f}, {1.0f, 1.0f}, 0.34f);
            },
            .params = tileBake,
        },
        {
            .key = std::move(screenKey).finish(),
            .makeEvaluator = [&]() {
                return surfaces::makeKumikoScreenEvaluator(
                    kumikoField, form.timberDark, form.emissiveSecondary,
                    0.55f + 0.35f * form.sacredLuminance);
            },
            .params = backdropBake,
        },
    }};
    const auto bakedTextures = bakeCachedBioCyberTextures(bakeEntries, optionalTaskGraph);

    const auto wallTex = surfaces::registerBakedTextures(
        compiler,
        "procedural2B://" + recipe.worldId + "/wall_mandala",
        bakedTextures[0]);

    const auto deckTex = surfaces::registerBakedTextures(
        compiler,
        "procedural2B://" + recipe.worldId + "/sanctum_deck",
        bakedTextures[1]);

    const auto screenTex = surfaces::registerBakedTextures(
        compiler,
        "procedural2B://" + recipe.worldId + "/energy_lattice",
        bakedTextures[2]);

    environment::ArchitecturalMaterialSet archMats{};
    {
        SemanticMaterialSpec s{};
        s.name = "biocyber_mandala_wall";
        s.role = SemanticMaterialRole::ArchitecturalBackdrop;
        s.metallicFactor = 0.25f + 0.45f * dark;
        s.roughnessFactor = 0.36f;
        s.emissiveFactor = form.emissivePrimary;
        s.emissiveStrength = 1.15f;
        s.baseColorTex = wallTex.baseColorTex;
        if (!budget.selectiveUnlitArchitecture) {
            s.metallicRoughnessTex = wallTex.ormTex;
            s.normalTex = wallTex.normalTex;
            s.occlusionTex = wallTex.ormTex;
        }
        archMats.backdropWallPanel = compiler.addSemanticMaterial(s);
    }
    {
        SemanticMaterialSpec s{};
        s.name = "biocyber_sanctum_floor";
        s.role = SemanticMaterialRole::PrimaryDielectric;
        s.metallicFactor = glm::mix(0.08f, 0.32f, dark);
        s.roughnessFactor = glm::mix(0.38f, 0.20f, dark);
        s.emissiveFactor = form.emissivePrimary;
        s.emissiveStrength = 0.65f;
        s.baseColorTex = deckTex.baseColorTex;
        s.metallicRoughnessTex = deckTex.ormTex;
        s.normalTex = deckTex.normalTex;
        s.occlusionTex = deckTex.ormTex;
        archMats.deckFloor = compiler.addSemanticMaterial(s);
    }
    {
        SemanticMaterialSpec s{};
        s.name = "biocyber_lattice_screen";
        s.role = SemanticMaterialRole::ArchitecturalBackdrop;
        s.emissiveFactor = form.emissiveSecondary;
        s.emissiveStrength = 1.25f;
        s.baseColorTex = screenTex.baseColorTex;
        if (!budget.selectiveUnlitArchitecture) {
            s.metallicRoughnessTex = screenTex.ormTex;
            s.normalTex = screenTex.normalTex;
            s.occlusionTex = screenTex.ormTex;
        }
        archMats.kumikoScreen = compiler.addSemanticMaterial(s);
    }
    {
        SemanticMaterialSpec s{};
        s.name = "biocyber_pillar_alloy";
        s.role = SemanticMaterialRole::PrimaryDielectric;
        s.baseColorFactor = {form.stonePrimary.x, form.stonePrimary.y, form.stonePrimary.z, 1.0f};
        s.metallicFactor = glm::mix(0.28f, 0.72f, dark);
        s.roughnessFactor = glm::mix(0.42f, 0.24f, dark);
        s.baseColorTex = wallTex.baseColorTex;
        s.metallicRoughnessTex = wallTex.ormTex;
        s.normalTex = wallTex.normalTex;
        s.occlusionTex = wallTex.ormTex;
        archMats.structuralTimberOrMetal = compiler.addSemanticMaterial(s);
    }
    archMats.stoneCurbAndPlinth = archMats.structuralTimberOrMetal;

    // Hero #1 (`ExtendedPbr`): Anodized Temple Gold (Jedi) <-> Lacquered Obsidian Bronze (Sith):
    scene::MaterialIndex heroCageMat = scene::kInvalidIndex;
    {
        SemanticMaterialSpec s{};
        s.name = "holocron_aurum_obsidian_frame";
        s.role = SemanticMaterialRole::HeroCoatOrMetal;
        s.baseColorFactor = {
            glm::mix(0.92f, 0.16f, dark),
            glm::mix(0.74f, 0.08f, dark),
            glm::mix(0.32f, 0.09f, dark),
            1.0f,
        };
        s.metallicFactor = glm::mix(0.88f, 0.62f, dark);
        s.roughnessFactor = 0.18f;
        s.clearcoat = 0.94f;
        s.clearcoatRoughness = 0.05f;
        s.anisotropyStrength = 0.45f;
        heroCageMat = compiler.addSemanticMaterial(s);
    }
    archMats.heroLacquerTorii = heroCageMat;

    // Hero #2 (`ExtendedPbr`): Thin-Film Iridescent Holocron Crystal Core:
    scene::MaterialIndex holocronCoreMat = scene::kInvalidIndex;
    {
        SemanticMaterialSpec s{};
        s.name = "holocron_iridescent_kyber_core";
        s.role = SemanticMaterialRole::HeroIridescent;
        s.baseColorFactor = {
            glm::mix(0.35f, 0.85f, dark),
            glm::mix(0.88f, 0.12f, dark),
            glm::mix(0.96f, 0.18f, dark),
            1.0f,
        };
        s.roughnessFactor = 0.12f;
        s.emissiveFactor = form.emissivePrimary;
        s.emissiveStrength = 1.45f;
        s.iridescenceFactor = 0.95f;
        s.iridescenceIor = 1.48f;
        s.iridescenceThicknessMin = 210.0f;
        s.iridescenceThicknessMax = 540.0f;
        holocronCoreMat = compiler.addSemanticMaterial(s);
    }

    surfaces::LivingPhaseBankSpec conduitSpec{};
    conduitSpec.baseName = "temple_kyber_conduit";
    conduitSpec.emissiveColor = form.emissivePrimary;
    conduitSpec.baseStrength = 0.85f;
    conduitSpec.pulseAmplitude = 0.95f;
    conduitSpec.pulseFrequencyHz = glm::mix(0.26f, 0.44f, dark);
    conduitSpec.solitonSpeed = glm::mix(0.38f, 0.68f, dark);
    archMats.livingConduitBank = surfaces::compileLivingPhaseBank(compiler, conduitSpec);
    archMats.hasLivingConduits = true;

    surfaces::SculpturalLightRig baseRig{};
    baseRig.skyIrradiance = glm::mix(math::vec3(0.14f, 0.10f, 0.16f),
                                     math::vec3(0.68f, 0.78f, 0.92f),
                                     form.sacredLuminance);
    baseRig.groundIrradiance = glm::mix(math::vec3(0.16f, 0.05f, 0.05f),
                                        math::vec3(0.34f, 0.30f, 0.24f),
                                        form.sacredLuminance);
    baseRig.keyDirection = glm::normalize(math::vec3(-0.25f, 0.88f, -0.38f));
    baseRig.keyColor = glm::mix(math::vec3(1.0f, 0.38f, 0.26f),
                                math::vec3(1.05f, 0.96f, 0.84f),
                                form.sacredLuminance);

    environment::ArchitecturalGrammarParams archParams{};
    archParams.floorY = recipe.floorY;
    archParams.ceilingHeight = recipe.ceilingHeight;
    archParams.centerZ = recipe.centerZ;
    archParams.hallHalfWidthX = recipe.hallHalfWidthX;
    archParams.hallHalfDepthZ = recipe.hallHalfDepthZ;
    archParams.sideBayCount = 6u;
    archParams.cantedButtressTilt = glm::mix(0.03f, 0.16f, dark);
    archParams.circuitReliefAmount = 0.92f;

    const auto archOut = environment::synthesizeSanctuaryArchitecture(
        compiler, archParams, archMats, baseRig, rootSeed.child("temple_arch"), keepout);

    // 2. Extruded 8-Fold D4 Mandala Altar Wall Seal at -Z Sanctuary Focal Gate:
    {
        geometry::GraphExtrudeParams sealExtrude{};
        sealExtrude.name = "altar_d4_mandala_seal";
        sealExtrude.extrusionNormal = {0.0f, 0.0f, 1.0f};
        sealExtrude.extrusionDepth = 0.045f;
        sealExtrude.widthMultiplier = 1.6f;
        sealExtrude.stampNormalizedArcLengthInUvY = true;
        auto sealMesh = geometry::extrudePatternGraphRelief(mandalaCircuit, sealExtrude);
        const auto sealIdx = compiler.addMesh(std::move(sealMesh), false);

        math::mat4 sealXf = glm::translate(
            math::mat4(1.0f),
            {0.0f, recipe.floorY + recipe.ceilingHeight * 0.46f, recipe.centerZ - recipe.hallHalfDepthZ + 0.35f});
        sealXf = glm::scale(sealXf, math::vec3(2.35f, 2.35f, 1.0f));
        compiler.addLivingObject(
            "altar_mandala_energy_seal",
            sealIdx,
            archMats.livingConduitBank.materials[0],
            archMats.livingConduitBank.channels[0],
            sealXf);
    }

    // 3. Levitating Iridescent Holocron Octahedra + Monolith Obelisks Along Side Plinths:
    {
        const auto coreIdx = compiler.addMesh(
            buildHolocronOctahedronMesh("holocron_octahedron_core", 0.30f), false);
        const auto cageIdx = compiler.addMesh(
            buildHolocronCageMesh("holocron_aurum_cage", 0.34f, 0.018f), false);
        const auto obeliskIdx = compiler.addMesh(
            geometry::buildArchitecturalBox("cyber_monolith_obelisk", {0.26f, 1.25f, 0.26f}), false);

        geometry::SpatialInstancePacker corePacker;
        geometry::SpatialInstancePacker cagePacker;
        geometry::SpatialInstancePacker obeliskPacker;

        const SeedTree rankTree = rootSeed.child("holocron_rank");
        const float activeFrac = std::clamp(rho / 1.5f, 0.35f, 1.0f);

        for (std::size_t i = 0; i < archOut.botanicalAnchors.size(); ++i) {
            const auto& anchor = archOut.botanicalAnchors[i];
            if (keepout != nullptr && keepout->signedClearance(anchor.position) < 0.45f) continue;
            if (rankTree.densityRank(static_cast<std::uint32_t>(i)) > activeFrac) continue;

            if (anchor.isHeroPedestal || (i % 2u == 0u)) {
                const math::vec3 hoverPos = anchor.position + math::vec3(0.0f, 1.15f, 0.0f);
                math::mat4 xf = glm::translate(math::mat4(1.0f), hoverPos);
                xf = glm::rotate(xf, static_cast<float>(i) * 0.785398f, math::vec3(0.0f, 1.0f, 0.0f));
                xf = glm::rotate(xf, 0.32f, glm::normalize(math::vec3(1.0f, 0.0f, 1.0f)));
                corePacker.addInstance(xf);
                cagePacker.addInstance(xf);
            } else {
                math::mat4 oXf = glm::translate(
                    math::mat4(1.0f), anchor.position + math::vec3(0.0f, 1.25f, 0.0f));
                oXf = glm::rotate(oXf, anchor.facingYawRadians, math::vec3(0.0f, 1.0f, 0.0f));
                obeliskPacker.addInstance(oXf);
            }
        }

        (void)corePacker.emitIntoCompiler(compiler, "levitating_holocron_cores", coreIdx, holocronCoreMat, 14.0f);
        (void)cagePacker.emitIntoCompiler(compiler, "levitating_holocron_cages", cageIdx, heroCageMat, 14.0f);
        (void)obeliskPacker.emitIntoCompiler(
            compiler, "sanctum_monolith_obelisks", obeliskIdx, archMats.structuralTimberOrMetal, 14.0f);
    }

    // 4. Calibrated Jedi / Sith Atmosphere & Lighting:
    pbr::Atmosphere atmo{};
    atmo.zenithTint = glm::mix(math::vec3(0.18f, 0.28f, 0.48f),
                               math::vec3(0.04f, 0.02f, 0.04f), dark);
    atmo.horizonTint = glm::mix(math::vec3(0.62f, 0.72f, 0.85f),
                                math::vec3(0.24f, 0.06f, 0.05f), dark);
    atmo.groundTint = glm::mix(math::vec3(0.18f, 0.16f, 0.14f),
                               math::vec3(0.05f, 0.02f, 0.02f), dark);
    atmo.worldRadiance = glm::mix(0.78f, 0.34f, dark);
    compiler.setAtmosphere(atmo);

    pbr::LightDescriptor keyLight{};
    keyLight.kind = pbr::LightKind::Directional;
    keyLight.positionOrDirection = glm::normalize(math::vec3(0.25f, -0.88f, 0.38f));
    keyLight.color = baseRig.keyColor;
    keyLight.radiance = glm::mix(3.1f, 2.2f, dark);
    keyLight.castsShadow = (budget.tier == PerformanceTier::High);
    compiler.addPunctualLight(keyLight);

    if (budget.emitClusteredPunctualLights) {
        std::uint32_t emitted = 0u;
        for (std::size_t i = 0; i < archOut.emitters.size() && emitted < budget.maxPunctualLights; i += 2u) {
            const auto& em = archOut.emitters[i];
            pbr::LightDescriptor pt{};
            pt.kind = pbr::LightKind::Point;
            pt.positionOrDirection = em.position;
            pt.color = form.emissivePrimary;
            pt.radiance = 6.2f;
            pt.rangeMeters = 6.0f;
            pt.falloffExponent = 2.0f;
            compiler.addPunctualLight(pt);
            ++emitted;
        }
    }

    return compiler.finalize(keepout);
}

} // namespace mgfx::procedural2B::worlds
