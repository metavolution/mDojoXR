#include "render/procedural2B/Room03BDomains.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/environment/StarfieldNebula2B.h"
#include "mgfx/procedural2B/patterns/CircuitRouter.h"
#include "mgfx/procedural2B/patterns/HoneycombVoronoi.h"
#include "mgfx/procedural2B/patterns/ReactionDiffusion.h"
#include "mgfx/procedural2B/surfaces/LivingMaterialCompiler.h"
#include "mgfx/procedural2B/surfaces/PatternTextureBaker.h"
#include "render/DojoFloor.h"

namespace mdojo::procedural2B::detail {

using namespace mgfx::procedural2B;

namespace {

// Builds a faceted sacred Holocron octahedron mesh (24 flat-shaded vertices, 8 faces).
[[nodiscard]] mgfx::scene::MeshData buildHolocronOctahedronMesh(
    const std::string& name,
    float radius) {
    mgfx::scene::MeshData mesh{};
    mesh.name = name;
    mesh.vertices.reserve(24u);
    mesh.indices.reserve(24u);

    const mgfx::math::vec3 top{0.0f, radius * 1.18f, 0.0f};
    const mgfx::math::vec3 bot{0.0f, -radius * 1.18f, 0.0f};
    const std::array<mgfx::math::vec3, 4> eq = {{
        { radius, 0.0f,  0.0f},
        { 0.0f,   0.0f, -radius},
        {-radius, 0.0f,  0.0f},
        { 0.0f,   0.0f,  radius},
    }};

    auto emitTri = [&](const mgfx::math::vec3& a,
                       const mgfx::math::vec3& b,
                       const mgfx::math::vec3& c) {
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        const mgfx::math::vec3 n = glm::normalize(glm::cross(b - a, c - a));
        const mgfx::math::vec3 t = glm::normalize(b - a);
        const mgfx::math::vec4 t4{t.x, t.y, t.z, 1.0f};
        const mgfx::math::vec4 white{1.0f};
        mesh.vertices.push_back({a, n, {0.5f, 1.0f}, white, t4});
        mesh.vertices.push_back({b, n, {0.0f, 0.0f}, white, t4});
        mesh.vertices.push_back({c, n, {1.0f, 0.0f}, white, t4});
        mesh.indices.push_back(base + 0u);
        mesh.indices.push_back(base + 1u);
        mesh.indices.push_back(base + 2u);
    };

    for (std::size_t i = 0; i < 4u; ++i) {
        const std::size_t next = (i + 1u) % 4u;
        emitTri(top, eq[next], eq[i]);
        emitTri(bot, eq[i], eq[next]);
    }
    return mesh;
}

} // namespace

[[nodiscard]] EnclosedArchitectureSynthesisResult synthesizeEnclosed6BayArchitectureDomain(
    const Room03BParsedRecipe& parsed,
    const worlds::FormLanguageVector& form,
    const ResolvedProc2BBudget& archBudget,
    const surfaces::SculpturalLightRig& baseRig,
    const ISpatialKeepoutField& keepout,
    mgfx::core::TaskGraph& pool) {
    EnclosedArchitectureSynthesisResult res{};
    const SeedTree rootSeed(parsed.seed ^ 0x2BA8C417EC70ull);
    SceneCompiler compiler("room03b_architecture", parsed.seed, archBudget);

    // 1. Bake L0 Toksvig-filtered PBR + Linear-`.a` Emissive Architectural Textures:
    patterns::CircuitRouterParams wallCircuitParams{};
    wallCircuitParams.symmetry = patterns::CircuitSymmetryMode::QuadrantD2;
    wallCircuitParams.busBundleCount =
        static_cast<std::uint32_t>(std::lround(4.0f + 5.0f * form.cyberCircuitry));
    wallCircuitParams.lanesPerBundle = 3u;
    wallCircuitParams.activeFraction = std::clamp(0.35f + 0.65f * form.cyberCircuitry, 0.18f, 1.0f);
    const auto wallCircuitGraph = patterns::generateCircuitPattern(
        wallCircuitParams, rootSeed.child("tex/wall_circuit"));

    patterns::HoneycombVoronoiParams kumikoParams{};
    kumikoParams.mode = patterns::CellularPatternMode::KumikoAsanoha;
    kumikoParams.hexRadius = 0.24f;
    kumikoParams.ribHalfWidth = 0.015f;
    const auto kumikoField = patterns::generateHoneycombVoronoi(
        kumikoParams, rootSeed.child("tex/kumiko"));

    patterns::ReactionDiffusionParams rdParams{};
    rdParams.preset = patterns::GrayScottPreset::LabyrinthMaze;
    rdParams.width = archBudget.reactionDiffusionGridSize;
    rdParams.height = archBudget.reactionDiffusionGridSize;
    rdParams.steps = archBudget.reactionDiffusionSteps;
    const auto carvingField = patterns::solveReactionDiffusion(
        rdParams, rootSeed.child("tex/temple_carving"), &pool);

    surfaces::TextureBakeParams tileBake{};
    tileBake.width = archBudget.baseTileResolution;
    tileBake.height = archBudget.baseTileResolution;
    tileBake.bakeNormalAndOrm = true;

    surfaces::TextureBakeParams wallBake = tileBake;
    wallBake.retainEmissiveInBaseColorAlpha = archBudget.selectiveUnlitArchitecture;

    const auto wallTexSet = surfaces::bakeProceduralTextureSet(
        surfaces::makeTimberWithInlayEvaluator(
            form.timberPrimary,
            form.timberDark,
            form.emissivePrimary,
            rootSeed.child("tex/wall_eval"),
            form.cyberCircuitry > 0.10f ? &wallCircuitGraph : nullptr),
        wallBake, &pool);
    const auto wallTex = surfaces::registerBakedTextures(
        compiler, "procedural2B://room03b/arch/wall_inlay", wallTexSet);

    surfaces::TextureBakeParams kumikoBake = tileBake;
    kumikoBake.bakeNormalAndOrm = !archBudget.selectiveUnlitArchitecture;
    const auto kumikoTexSet = surfaces::bakeProceduralTextureSet(
        surfaces::makeKumikoScreenEvaluator(
            kumikoField,
            form.timberDark * 1.15f,
            glm::mix(mgfx::math::vec3(0.96f, 0.89f, 0.75f), form.emissiveSecondary, 0.45f),
            0.48f + 0.40f * form.sacredLuminance),
        kumikoBake, &pool);
    const auto kumikoTex = surfaces::registerBakedTextures(
        compiler, "procedural2B://room03b/arch/kumiko_shoji", kumikoTexSet);

    const auto stoneTexSet = surfaces::bakeProceduralTextureSet(
        surfaces::makeStonePatinaEvaluator(
            form.stonePrimary,
            glm::mix(mgfx::math::vec3(0.24f, 0.36f, 0.22f),
                     form.emissivePrimary * 0.45f,
                     form.cyberCircuitry * 0.40f),
            rootSeed.child("tex/plinth_stone"),
            &carvingField),
        tileBake, &pool);
    const auto stoneTex = surfaces::registerBakedTextures(
        compiler, "procedural2B://room03b/arch/plinth_stone", stoneTexSet);

    // 2. Compile 3-Class Semantic Architectural Material Palette:
    environment::ArchitecturalMaterialSet archMats{};
    {
        SemanticMaterialSpec wallMat{};
        wallMat.name = "room03b_wall_and_ceiling_inlay";
        wallMat.role = SemanticMaterialRole::ArchitecturalBackdrop;
        wallMat.baseColorTex = wallTex.baseColorTex;
        if (!archBudget.selectiveUnlitArchitecture) {
            wallMat.normalTex = wallTex.normalTex;
            wallMat.metallicRoughnessTex = wallTex.ormTex;
            wallMat.occlusionTex = wallTex.ormTex;
        }
        wallMat.emissiveFactor = form.emissivePrimary;
        wallMat.emissiveStrength = 0.58f + 0.85f * form.cyberCircuitry;
        archMats.backdropWallPanel = compiler.addSemanticMaterial(wallMat);
    }
    {
        SemanticMaterialSpec screenMat{};
        screenMat.name = "room03b_kumiko_luminaire_screen";
        screenMat.role = SemanticMaterialRole::ArchitecturalBackdrop;
        screenMat.baseColorTex = kumikoTex.baseColorTex;
        if (!archBudget.selectiveUnlitArchitecture) {
            screenMat.normalTex = kumikoTex.normalTex;
            screenMat.metallicRoughnessTex = kumikoTex.ormTex;
            screenMat.occlusionTex = kumikoTex.ormTex;
        }
        screenMat.emissiveFactor = form.emissiveSecondary;
        screenMat.emissiveStrength = 1.05f + 0.75f * form.sacredLuminance;
        archMats.kumikoScreen = compiler.addSemanticMaterial(screenMat);
    }
    {
        SemanticMaterialSpec frameMat{};
        frameMat.name = "room03b_structural_portal_ribs";
        frameMat.role = SemanticMaterialRole::PrimaryDielectric;
        frameMat.baseColorTex = wallTex.baseColorTex;
        frameMat.normalTex = wallTex.normalTex;
        frameMat.metallicRoughnessTex = wallTex.ormTex;
        frameMat.occlusionTex = wallTex.ormTex;
        frameMat.baseColorFactor = {0.84f, 0.80f, 0.76f, 1.0f};
        frameMat.roughnessFactor = 0.56f;
        frameMat.metallicFactor = 0.06f + 0.38f * form.monolithicGravity;
        archMats.structuralTimberOrMetal = compiler.addSemanticMaterial(frameMat);
    }
    {
        SemanticMaterialSpec plinthMat{};
        plinthMat.name = "room03b_carved_plinth_and_dais";
        plinthMat.role = SemanticMaterialRole::PrimaryDielectric;
        plinthMat.baseColorTex = stoneTex.baseColorTex;
        plinthMat.normalTex = stoneTex.normalTex;
        plinthMat.metallicRoughnessTex = stoneTex.ormTex;
        plinthMat.occlusionTex = stoneTex.ormTex;
        plinthMat.roughnessFactor = 0.80f;
        archMats.stoneCurbAndPlinth = compiler.addSemanticMaterial(plinthMat);
    }
    {
        // Hero ExtendedPbr Clearcoat / Brushed-Bronze Cyber-Torii Portal:
        SemanticMaterialSpec toriiMat{};
        toriiMat.name = "room03b_hero_urushi_torii";
        toriiMat.role = SemanticMaterialRole::HeroCoatOrMetal;
        toriiMat.baseColorFactor = {
            glm::mix(0.70f, form.timberPrimary.x, form.monolithicGravity * 0.70f),
            glm::mix(0.11f, form.timberPrimary.y, form.monolithicGravity * 0.70f),
            glm::mix(0.08f, form.timberPrimary.z, form.monolithicGravity * 0.70f),
            1.0f};
        toriiMat.roughnessFactor = 0.22f;
        toriiMat.metallicFactor = 0.10f + 0.48f * form.monolithicGravity;
        toriiMat.clearcoat = 0.92f;
        toriiMat.clearcoatRoughness = 0.06f;
        archMats.heroLacquerTorii = compiler.addSemanticMaterial(toriiMat);
    }

    surfaces::LivingPhaseBankSpec conduitSpec{};
    conduitSpec.baseName = "room03b_living_conduit";
    conduitSpec.emissiveColor = form.emissivePrimary;
    conduitSpec.baseStrength = 0.78f;
    conduitSpec.pulseAmplitude = 0.78f;
    conduitSpec.pulseFrequencyHz = 0.28f;
    conduitSpec.solitonSpeed = 0.44f;
    archMats.livingConduitBank = surfaces::compileLivingPhaseBank(compiler, conduitSpec);
    archMats.hasLivingConduits = true;

    // 3. Synthesize Accepted 6-Bay `15 x 21 m` Enclosed Sanctuary Envelope:
    //    `emitDeckAndCurbs = false` because the `floor` domain owns the conforming
    //    `kDojoDeckY` combat court, Engawa walkway, and stone moat curbs!
    environment::ArchitecturalGrammarParams archParams{};
    archParams.floorY = kDojoDeckY;
    archParams.ceilingHeight = 4.60f;
    archParams.deckHalfWidthX = 4.50f;
    archParams.deckHalfDepthZ = 5.00f;
    archParams.centerZ = -2.0f;
    archParams.hallHalfWidthX = 7.50f;
    archParams.hallHalfDepthZ = 10.50f;
    archParams.sunkenGardenDepth = 0.24f;
    archParams.sideBayCount = 6u; // 6 x 3.50 m bays = 21.0 m (`Z in [-12.5, +8.5]`)
    archParams.openFrontHangarPortal = parsed.openFrontPortal;
    archParams.emitDeckAndCurbs = false;
    archParams.enclosedSanctuaryDetail = true;
    archParams.openSkylightOculus = parsed.starfield;
    archParams.cantedButtressTilt = 0.08f * form.monolithicGravity;
    archParams.circuitReliefAmount = std::max(0.28f, form.cyberCircuitry);

    res.archOut = environment::synthesizeSanctuaryArchitecture(
        compiler, archParams, archMats, baseRig, rootSeed.child("sanctuary_6bay"), &keepout);

    // 3b. Deep-Space `StarfieldNebula2B` Galactic Vista above the Open Skylight Oculus
    //     and through the optional `-Z` Spaceship Sanctuary Portal (`?portal=open`):
    if (parsed.starfield) {
        environment::StarfieldNebulaParams starParams{};
        starParams.domeRadius = 42.0f;
        starParams.centerOffset = {0.0f, kDojoDeckY + 2.0f, -2.0f};
        starParams.hemisphereFrontOnly = parsed.openFrontPortal;
        starParams.maxStars = archBudget.highTessellation() ? 420u
            : (archBudget.mobileMediumGeometry ? 320u : 220u);
        starParams.nebulaRibbonCount = archBudget.highTessellation() ? 6u
            : (archBudget.mobileMediumGeometry ? 5u : 4u);
        starParams.featureDensity = archBudget.clampedDensity;
        starParams.primaryNebulaColor = form.emissivePrimary;
        starParams.secondaryNebulaColor = form.emissiveSecondary;
        environment::synthesizeStarfieldAndNebula2B(
            compiler, starParams, rootSeed.child("skylight_starfield_nebula"));
    }

    res.fullRig = baseRig;
    res.fullRig.floorY = res.archOut.gardenBedY;
    res.fullRig.bounceEmitters = res.archOut.emitters;

    // 4. Jedi / Sith / Bio-Cyber Sanctuary Accent: Twin Levitating Iridescent Holocrons
    //    flanking the -Z Cyber-Torii altar dais (`Front` sightline):
    if (parsed.worldKind == Room03BWorldKind::JediCyberTemple ||
        parsed.worldKind == Room03BWorldKind::SithCyberTemple ||
        parsed.worldKind == Room03BWorldKind::BioCyberBlend ||
        form.cyberCircuitry > 0.55f) {
        SemanticMaterialSpec holocronMatSpec{};
        holocronMatSpec.name = "room03b_hero_holocron_crystal";
        holocronMatSpec.role = SemanticMaterialRole::HeroIridescent;
        holocronMatSpec.baseColorFactor = {
            form.emissivePrimary.x * 0.65f + 0.20f,
            form.emissivePrimary.y * 0.65f + 0.20f,
            form.emissivePrimary.z * 0.65f + 0.20f,
            1.0f};
        holocronMatSpec.roughnessFactor = 0.14f;
        holocronMatSpec.metallicFactor = 0.20f;
        holocronMatSpec.iridescenceFactor = 0.92f;
        holocronMatSpec.iridescenceIor = 1.38f;
        holocronMatSpec.iridescenceThicknessMin = 180.0f;
        holocronMatSpec.iridescenceThicknessMax = 480.0f;
        holocronMatSpec.emissiveFactor = form.emissivePrimary;
        holocronMatSpec.emissiveStrength = 0.85f;
        const auto holocronMat = compiler.addSemanticMaterial(holocronMatSpec);

        auto holoMesh = buildHolocronOctahedronMesh("sanctuary_holocron", 0.30f);
        surfaces::stampNormalizedArcLengthToUvY(
            holoMesh, {0.0f, -0.36f, 0.0f}, {0.0f, 1.0f, 0.0f}, false);
        const auto holoMeshIdx = compiler.addMesh(std::move(holoMesh), /*partitionIntoChunks=*/false);

        std::vector<mgfx::math::mat4> holoTransforms;
        for (float side : {-1.0f, 1.0f}) {
            mgfx::math::mat4 xf = glm::translate(
                mgfx::math::mat4(1.0f),
                {side * 2.15f, kDojoDeckY + 1.48f, -11.35f});
            xf = glm::rotate(xf, side * 0.38f, mgfx::math::vec3(0.0f, 1.0f, 0.15f));
            holoTransforms.push_back(xf);
        }
        compiler.addLivingObject(
            "altar_living_holocrons",
            holoMeshIdx,
            holocronMat,
            archMats.livingConduitBank.channelForBucket(1u),
            mgfx::math::mat4(1.0f),
            std::move(holoTransforms));
    }

    // 5. Sanctuary 3-Tint Atmosphere & Lighting (Directional Key + High-Tier Clustered Lanterns):
    mgfx::pbr::Atmosphere atmo{};
    atmo.zenithTint = glm::mix(
        mgfx::math::vec3(0.05f, 0.08f, 0.16f),
        mgfx::math::vec3(0.22f, 0.34f, 0.58f),
        form.sacredLuminance);
    atmo.horizonTint = glm::mix(
        mgfx::math::vec3(0.14f, 0.16f, 0.22f),
        mgfx::math::vec3(0.74f, 0.78f, 0.88f),
        form.sacredLuminance);
    atmo.groundTint = glm::mix(
        mgfx::math::vec3(0.06f, 0.05f, 0.07f),
        mgfx::math::vec3(0.24f, 0.21f, 0.18f),
        form.sacredLuminance);
    atmo.worldRadiance = 0.44f + 0.46f * form.sacredLuminance;
    atmo.pulse = 0.0f;
    compiler.setAtmosphere(atmo);

    {
        mgfx::pbr::LightDescriptor keyLight{};
        keyLight.kind = mgfx::pbr::LightKind::Directional;
        keyLight.positionOrDirection = glm::normalize(mgfx::math::vec3(0.38f, -0.82f, 0.42f));
        keyLight.color = baseRig.keyColor;
        keyLight.radiance = 1.85f + 1.75f * form.sacredLuminance;
        keyLight.castsShadow = (archBudget.tier == PerformanceTier::High);
        compiler.addPunctualLight(keyLight);
    }

    if (archBudget.emitClusteredPunctualLights) {
        std::uint32_t emitted = 0u;
        for (std::size_t i = 0; i < res.archOut.emitters.size() && emitted < archBudget.maxPunctualLights; i += 2u) {
            const auto& em = res.archOut.emitters[i];
            mgfx::pbr::LightDescriptor pt{};
            pt.kind = mgfx::pbr::LightKind::Point;
            pt.positionOrDirection = em.position;
            pt.color = em.linearColor;
            pt.radiance = 5.4f;
            pt.rangeMeters = em.radius * 1.25f;
            pt.falloffExponent = 2.0f;
            pt.castsShadow = false;
            compiler.addPunctualLight(pt);
            ++emitted;
        }
    }

    res.world = compiler.finalize(&keepout);
    return res;
}

} // namespace mdojo::procedural2B::detail
