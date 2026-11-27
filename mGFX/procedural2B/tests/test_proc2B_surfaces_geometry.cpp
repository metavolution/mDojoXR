#include <cmath>
#include <iostream>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/procedural2B/core/QualityBudgetMatrix.h"
#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/geometry/InstancingPacker.h"
#include "mgfx/procedural2B/geometry/ReliefExtruder.h"
#include "mgfx/procedural2B/geometry/TubeSweeper.h"
#include "mgfx/procedural2B/patterns/CircuitRouter.h"
#include "mgfx/procedural2B/patterns/HoneycombVoronoi.h"
#include "mgfx/procedural2B/patterns/PathGraphBridge.h"
#include "mgfx/procedural2B/patterns/SpaceColonization.h"
#include "mgfx/procedural2B/patterns/ZenSandField.h"
#include "mgfx/procedural2B/surfaces/LivingMaterialCompiler.h"
#include "mgfx/procedural2B/surfaces/PatternSurfaceAdapter.h"
#include "mgfx/procedural2B/surfaces/PatternTextureBaker.h"
#include "mgfx/procedural2B/surfaces/SculpturalLightBaker.h"
#include "mgfx/procedural2B/surfaces/SurfaceBakeCache.h"
#include "mgfx/scene/BlockTextureEncoder.h"

namespace {

bool require(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        return false;
    }
    return true;
}

bool testToksvigTextureBakerAndSha256() {
    using namespace mgfx::procedural2B;
    using namespace mgfx::procedural2B::surfaces;
    bool ok = true;

    // High-frequency sub-Nyquist normal ripple (16 cycles across 64 texels = 4 texels/wave)
    // with low base roughness (0.08): Toksvig mip filtering MUST widen perceptual roughness!
    auto highFreqEval = [](const mgfx::math::vec2& uv) -> SurfaceTexelSample {
        const float wave = std::sin(uv.x * 16.0f * 6.2831853f) *
                           std::cos(uv.y * 16.0f * 6.2831853f);
        SurfaceTexelSample s{};
        s.linearAlbedo = {0.4f, 0.5f, 0.6f};
        s.emissiveMask = (uv.x > 0.5f) ? 0.8f : 0.0f;
        s.height = 0.04f * wave;
        s.roughness = 0.08f;
        s.metallic = 0.2f;
        s.ao = 0.9f;
        return s;
    };

    TextureBakeParams bakeParams{};
    bakeParams.width = 64u;
    bakeParams.height = 64u;
    bakeParams.normalHeightScale = 2.0f;
    bakeParams.toksvigStrength = 0.75f;

    const auto setA = bakeProceduralTextureSet(highFreqEval, bakeParams);
    const auto setB = bakeProceduralTextureSet(highFreqEval, bakeParams);

    ok &= require(setA.baseColor != nullptr && setA.normal != nullptr && setA.metallicRoughnessAo != nullptr,
                  "PatternTextureBaker failed to produce all 3 TexturePayloads");
    ok &= require(setA.baseColor->contentSha256().size() == 64u &&
                      setA.baseColor->contentSha256() == setB.baseColor->contentSha256(),
                  "PatternTextureBaker TexturePayload SHA-256 non-deterministic or invalid");
    ok &= require(setA.metallicRoughnessAo->mipLevels() == 7u, // 64 -> 32 -> 16 -> 8 -> 4 -> 2 -> 1
                  "PatternTextureBaker mip count mismatch for 64x64 texture");

    // Inspect roughness (G channel = byte offset + 1) at mip 0 vs top 1x1 mip 6:
    const auto ormBytes = setA.metallicRoughnessAo->bytes();
    const auto ormMips = setA.metallicRoughnessAo->mips();
    const std::uint8_t mip0Rough = ormBytes[ormMips.front().offset + 1u];
    const std::uint8_t topMipRough = ormBytes[ormMips.back().offset + 1u];
    ok &= require(topMipRough > mip0Rough + 25u,
                  "Toksvig normal-variance mip filter did not widen roughness on high-frequency normal map");

    // Verify Option 7A: when `emitOrm == true`, `baseColor.a` is pure opaque 255 while
    // linear `emissiveMask` average (~0.4 = 102/255) is stored in `ORME.a`:
    const auto colBytes = setA.baseColor->bytes();
    const auto colMips = setA.baseColor->mips();
    const std::uint8_t topColorAlpha = colBytes[colMips.back().offset + 3u];
    const std::uint8_t topOrmEmissiveAlpha = ormBytes[ormMips.back().offset + 3u];
    ok &= require(topColorAlpha == 255u,
                  "BaseColor .a must be opaque 255 when ORME .a carries emissiveMask");
    ok &= require(topOrmEmissiveAlpha >= 95u && topOrmEmissiveAlpha <= 110u,
                  "ORME .a linear emissive mask was corrupted during mip filtering");

    // Verify 1-texture `!emitOrm` unlit bake preserves linear `emissiveMask` in `baseColor.a`:
    TextureBakeParams unlitBake = bakeParams;
    unlitBake.bakeNormalAndOrm = false;
    const auto unlitSet = bakeProceduralTextureSet(highFreqEval, unlitBake);
    const std::uint8_t unlitTopAlpha =
        unlitSet.baseColor->bytes()[unlitSet.baseColor->mips().back().offset + 3u];
    ok &= require(unlitTopAlpha >= 95u && unlitTopAlpha <= 110u,
                  "1-texture unlit BaseColor .a linear emissive mask was corrupted");

    // Verify Option 6A hardware block encoders (`MobileAstc4x4Eac` & `DesktopBc7Bc5`):
    TextureBakeParams mobileBake = bakeParams;
    mobileBake.compression = TextureBakeCompression::MobileAstc4x4Eac;
    const auto mobileSet = bakeProceduralTextureSet(highFreqEval, mobileBake);
    ok &= require(mobileSet.baseColor->format() == mgfx::scene::TexturePayloadFormat::Astc4x4Srgb &&
                      mobileSet.normal->format() == mgfx::scene::TexturePayloadFormat::EacR11G11Unorm &&
                      mobileSet.metallicRoughnessAo->format() == mgfx::scene::TexturePayloadFormat::Astc4x4Unorm,
                  "MobileAstc4x4Eac format assignment mismatch");
    ok &= require(mobileSet.baseColor->mips().front().size == 4096u &&
                      setA.baseColor->mips().front().size == 16384u,
                  "ASTC 4x4 mip-0 byte footprint must be exact 4x compression (4096 vs 16384)");

    // Decode mip-0 ASTC RGB block 0 and EAC_R11G11 normal block 0 and check round-trip fidelity:
    std::uint8_t decodedAstc[64]{};
    mgfx::scene::decodeAstc4x4BlockUnorm8(mobileSet.baseColor->bytes().data(), true, decodedAstc);
    double colorSqErr = 0.0;
    for (std::uint32_t by = 0; by < 4u; ++by) {
        for (std::uint32_t bx = 0; bx < 4u; ++bx) {
            const std::size_t srcIdx = (static_cast<std::size_t>(by) * 64u + bx) * 4u;
            const std::size_t decIdx = (static_cast<std::size_t>(by) * 4u + bx) * 4u;
            for (std::size_t c = 0; c < 3u; ++c) {
                const double d = static_cast<double>(colBytes[srcIdx + c]) -
                                 static_cast<double>(decodedAstc[decIdx + c]);
                colorSqErr += d * d;
            }
            ok &= require(decodedAstc[decIdx + 3u] == 255u, "ASTC CEM=8 decoded alpha must be 255");
        }
    }
    ok &= require((colorSqErr / 48.0) <= 4.0, "ASTC 4x4 RGB block MSE exceeded tolerance");

    std::array<float, 2> decodedEac[16]{};
    mgfx::scene::decodeEacR11G11BlockFloat(mobileSet.normal->bytes().data(), decodedEac);
    const auto normBytes = setA.normal->bytes();
    double normalSqErr = 0.0;
    for (std::uint32_t by = 0; by < 4u; ++by) {
        for (std::uint32_t bx = 0; bx < 4u; ++bx) {
            const std::size_t srcIdx = (static_cast<std::size_t>(by) * 64u + bx) * 4u;
            const std::size_t decIdx = static_cast<std::size_t>(by) * 4u + bx;
            const double dx = (static_cast<double>(normBytes[srcIdx + 0u]) / 255.0) - decodedEac[decIdx][0];
            const double dy = (static_cast<double>(normBytes[srcIdx + 1u]) / 255.0) - decodedEac[decIdx][1];
            normalSqErr += dx * dx + dy * dy;
        }
    }
    ok &= require((normalSqErr / 32.0) < 1.0e-3, "EAC_R11G11 normal block MSE exceeded tolerance");

    TextureBakeParams bcBake = bakeParams;
    bcBake.compression = TextureBakeCompression::DesktopBc7Bc5;
    const auto bcSet = bakeProceduralTextureSet(highFreqEval, bcBake);
    ok &= require(bcSet.baseColor->format() == mgfx::scene::TexturePayloadFormat::Bc7Srgb &&
                      bcSet.normal->format() == mgfx::scene::TexturePayloadFormat::Bc5Unorm &&
                      bcSet.metallicRoughnessAo->format() == mgfx::scene::TexturePayloadFormat::Bc7Unorm &&
                      bcSet.baseColor->mips().front().size == 4096u,
                  "DesktopBc7Bc5 format or size mismatch");

    return ok;
}

bool testGeometryAndFull3ClassSceneCompilation() {
    using namespace mgfx::procedural2B;
    using namespace mgfx::procedural2B::patterns;
    using namespace mgfx::procedural2B::surfaces;
    using namespace mgfx::procedural2B::geometry;
    bool ok = true;

    const SeedTree rootSeed(0x2B3344556677ull);

    // Build L0/L1/L2/L3 assets and compile through SceneCompiler on both Med & High tiers:
    CircuitRouterParams circParams{};
    circParams.symmetry = CircuitSymmetryMode::QuadrantD2;
    const auto circuitGraph = generateCircuitPattern(circParams, rootSeed.child("circuit"));

    SpaceColonizationParams treeParams{};
    treeParams.maxAttractors = 140u;
    const auto treeGraph = generateSpaceColonization(treeParams, rootSeed.child("bonsai"));

    ZenSandFieldParams sandParams{};
    sandParams.stones = {{.center = {0.0f, 0.0f}, .radii = {0.4f, 0.3f}}};
    const ZenSandField sandField(sandParams, rootSeed.child("sand"));

    TextureBakeParams texParams{};
    texParams.width = 64u;
    texParams.height = 64u;
    const auto timberTextures = bakeProceduralTextureSet(
        makeTimberWithInlayEvaluator(
            {0.42f, 0.28f, 0.16f}, {0.20f, 0.12f, 0.07f}, {0.15f, 0.85f, 0.75f},
            rootSeed.child("timber"), &circuitGraph),
        texParams);

    for (PerformanceTier tier : {PerformanceTier::Med, PerformanceTier::High}) {
        const auto budget = resolveQualityBudget(tier, 1.0f);
        SceneCompiler compiler("p3_integration_world", rootSeed.key(), budget);

        const auto regTex = registerBakedTextures(compiler, "procedural2B://p3/timber", timberTextures);
        ok &= require(regTex.baseColorTex != mgfx::scene::kNoTexture,
                      "Failed to register baked procedural TexturePayload into SceneCompiler");

        // Class 1: ArchitecturalBackdrop (TexturedUnlit on Med, CorePbr on High)
        SemanticMaterialSpec wallSpec{};
        wallSpec.name = "dojo_wall_inlay";
        wallSpec.role = SemanticMaterialRole::ArchitecturalBackdrop;
        wallSpec.baseColorTex = regTex.baseColorTex;
        wallSpec.normalTex = regTex.normalTex;
        wallSpec.metallicRoughnessTex = regTex.ormTex;
        wallSpec.occlusionTex = regTex.ormTex;
        wallSpec.emissiveFactor = {0.15f, 0.85f, 0.75f};
        wallSpec.emissiveStrength = 1.1f;
        const auto wallMat = compiler.addSemanticMaterial(wallSpec);

        // Class 2: PrimaryDielectric (CorePbr on both Med and High)
        SemanticMaterialSpec barkSpec{};
        barkSpec.name = "bonsai_bark";
        barkSpec.role = SemanticMaterialRole::PrimaryDielectric;
        barkSpec.baseColorFactor = {0.32f, 0.22f, 0.15f, 1.0f};
        barkSpec.roughnessFactor = 0.82f;
        const auto barkMat = compiler.addSemanticMaterial(barkSpec);

        // Class 3: HeroIridescent (ExtendedPbr) + L3 LivingPhaseBank:
        SemanticMaterialSpec heroSpec{};
        heroSpec.name = "iridescent_holocron";
        heroSpec.role = SemanticMaterialRole::HeroIridescent;
        heroSpec.baseColorFactor = {0.85f, 0.90f, 1.0f, 1.0f};
        heroSpec.clearcoat = 0.8f;
        heroSpec.iridescenceFactor = 0.9f;
        const auto heroMat = compiler.addSemanticMaterial(heroSpec);

        LivingPhaseBankSpec livingSpec{};
        livingSpec.baseName = "circuit_ribbon";
        const auto livingBank = compileLivingPhaseBank(compiler, livingSpec);

        // Build L1 panel + sculptural vertex lighting:
        SculpturalLightRig rig{};
        rig.bounceEmitters.push_back({.position = {0.0f, 1.2f, 0.5f}, .linearColor = {0.2f, 0.9f, 0.8f}});
        auto panelMesh = buildSubdividedPanel("wall_panel", {0.0f, 1.5f, -3.0f}, {2.0f, 0.0f, 0.0f}, {0.0f, 1.5f, 0.0f}, 6u, 6u);
        bakeSculpturalVertexLighting(panelMesh, rig, tier, SemanticMaterialRole::ArchitecturalBackdrop);

        // Build L1 extruded circuit relief with stamped normalized arc-length in uv.y:
        GraphExtrudeParams extParams{};
        extParams.name = "circuit_relief";
        extParams.stampNormalizedArcLengthInUvY = true;
        auto reliefMesh = extrudePatternGraphRelief(circuitGraph, extParams);

        // Build L1 ZenSandBasin & Boulder:
        auto sandMesh = buildZenSandBasinMesh("zen_sand", sandField, {-2.0f, -2.0f}, {2.0f, 2.0f}, 24u, 24u);
        auto boulderMesh = buildZenBoulderMesh("zen_boulder", {0.4f, 0.3f, 0.35f}, 10u, 14u, rootSeed.child("rock"));

        // Build L2 swept bonsai tree:
        TubeSweepParams sweepParams{};
        sweepParams.name = "bonsai_trunk";
        sweepParams.radialSegments = budget.splineRadialSegmentsPrimary;
        sweepParams.rootFlareScale = 0.35f;
        sweepParams.fluteLobeCount = 5u;
        sweepParams.fluteAmplitude = 0.25f;
        auto treeMesh = sweepPatternGraph(treeGraph, sweepParams);

        const auto panelIdx = compiler.addMesh(std::move(panelMesh));
        const auto reliefIdx = compiler.addMesh(std::move(reliefMesh));
        const auto sandIdx = compiler.addMesh(std::move(sandMesh));
        const auto boulderIdx = compiler.addMesh(std::move(boulderMesh));
        const auto treeIdx = compiler.addMesh(std::move(treeMesh));

        compiler.addObject("wall", panelIdx, wallMat);
        compiler.addObject("sand", sandIdx, wallMat);
        compiler.addObject("tree", treeIdx, barkMat);
        compiler.addLivingObject("living_circuit", reliefIdx,
                                 livingBank.materialForBucket(1u),
                                 livingBank.channelForBucket(1u));

        SpatialInstancePacker packer;
        for (int k = 0; k < 6; ++k) {
            packer.addInstance(glm::translate(mgfx::math::mat4(1.0f),
                                              {static_cast<float>(k) * 0.8f - 2.0f, 0.5f, 1.0f}));
        }
        const std::uint32_t batches = packer.emitIntoCompiler(
            compiler, "holocron_stones", boulderIdx, heroMat, 4.0f);
        ok &= require(batches >= 1u, "SpatialInstancePacker failed to emit instanced draw object");

        const auto compiled = compiler.finalize();
        ok &= require(compiled.receipt.sceneValidationPassed &&
                          compiled.receipt.validationErrorCount == 0u &&
                          compiled.livingObjects.size() == 1u &&
                          compiled.receipt.totalTriangles > 500u,
                      "P3 full L0-L3 scene compilation failed mgfx::scene::validateScene");

        // Verify P7.1 L3 ArcLengthPulseParams evaluation + DrawFeatures encoding:
        const auto& livingCh = compiled.livingObjects.front().channel;
        const auto pulse = evaluateLivingArcLengthPulse(livingCh, 1.25f);
        mgfx::DrawFeatures df{};
        df.emissiveScale = evaluateLivingChannelStrength(livingCh, 1.25f);
        df.arcLengthPulse = pulse;
        const auto encoded = mgfx::encodeDrawFeatures(df, mgfx::DrawVertexLayout::Full, false);
        ok &= require((encoded.flags & mgfx::pbr::kFeatureFlagArcLengthPulse) != 0u &&
                          (encoded.flags & mgfx::pbr::kFeatureFlagEmissiveScale) != 0u &&
                          encoded.extraData.x >= 0.0f && encoded.extraData.x < 1.0f &&
                          encoded.extraData.y > 0.0f &&
                          encoded.extraData.z > 1.0f &&
                          encoded.extraData.w == df.emissiveScale,
                      "P7.1 ArcLengthPulseParams failed to pack cleanly into DrawFeatures");
    }

    return ok;
}

bool testContemplativePatternSurfaceBakersAndReliefExtrusion() {
    using namespace mgfx::procedural2B;
    using namespace mgfx::procedural2B::patterns;
    using namespace mgfx::procedural2B::surfaces;
    using namespace mgfx::procedural2B::geometry;
    bool ok = true;

    const SeedTree seed(0x2BC0FFEE2026ull);
    PatternGenerationLimits limits{};
    limits.maxPathSamples = 16'384u;
    limits.maxWorkUnits = 32'000'000ull;
    limits.maxWorkingBytes = 16ull * 1024u * 1024u;

    TextureBakeParams bake{};
    bake.width = 128u;
    bake.height = 128u;
    bake.seamlessWrap = false;
    bake.samplesPerAxis = 1u;
    bake.dimensionPolicy = TextureDimensionPolicy::RequirePowerOfTwo;
    bake.maxWorkingBytes = limits.maxWorkingBytes;

    SurfaceBakeCache cache(8ull * 1024u * 1024u);
    PatternSurfaceStyle style{};
    FieldBandStyle band{};

    // 1. Enso surface bake + cache hit:
    const auto enso1 = bakeEnsoSurface(EnsoStrokeParams{}, seed.child("enso"), style, bake, limits, nullptr, &cache);
    const auto enso2 = bakeEnsoSurface(EnsoStrokeParams{}, seed.child("enso"), style, bake, limits, nullptr, &cache);
    ok &= require(enso1.has_value() && enso2.has_value() &&
                      enso1->realizationSha256 == enso2->realizationSha256 &&
                      enso2->stats.workUnits == enso1->stats.pathSamples,
                  "bakeEnsoSurface failed or missed SurfaceBakeCache on identical repeat");

    // 2. Wave interference periodic surface:
    TextureBakeParams waveBake = bake;
    waveBake.seamlessWrap = true;
    const auto wave = bakeWaveSurface(WaveInterferenceParams{}, seed.child("wave"), style, band, waveBake, limits);
    ok &= require(wave.has_value() && wave->textures.baseColor != nullptr,
                  "bakeWaveSurface failed to bake periodic nodal plate");

    // 3. Polar rosette + quasicrystal underlay:
    TextureBakeParams lineBake = bake;
    lineBake.width = 256u;
    lineBake.height = 256u;
    WaveInterferenceParams quasi{};
    quasi.preset = WavePreset::Quasicrystal;
    const auto ros = bakeRosetteSurface(PolarRosetteParams{}, seed.child("ros"), style, quasi, band, lineBake, limits);
    ok &= require(ros.has_value() && ros->textures.baseColor != nullptr,
                  "bakeRosetteSurface failed to bake rosette + quasicrystal underlay");

    // 4. Harmonic curves surface:
    const auto harm = bakeHarmonicSurface(HarmonicCurvesParams{}, seed.child("harm"), style, lineBake, limits);
    ok &= require(harm.has_value() && harm->textures.baseColor != nullptr,
                  "bakeHarmonicSurface failed to bake harmonograph surface");

    // 5. FlowLines surface:
    const auto flow = bakeFlowSurface(FlowLinesParams{}, seed.child("flow"), style, std::nullopt, band, lineBake, limits);
    ok &= require(flow.has_value() && flow->textures.baseColor != nullptr,
                  "bakeFlowSurface failed to bake streamline surface");

    // 6. StrataContours surface:
    const auto strata = bakeStrataSurface(StrataContoursParams{}, seed.child("strata"), style, std::nullopt, band, lineBake, limits);
    ok &= require(strata.has_value() && strata->textures.baseColor != nullptr,
                  "bakeStrataSurface failed to bake Marching-Squares strata surface");

    // 7. PathGraphBridge -> extrudePatternGraphRelief (LegacyDisconnectedPrisms + Wave-B ChamferedMiter):
    const auto rosettePaths = generatePolarRosette(PolarRosetteParams{}, seed.child("relief-ros"), limits);
    ok &= require(rosettePaths.has_value(), "generatePolarRosette for relief failed");
    if (rosettePaths) {
        PathGraphLoweringParams lowerP{};
        lowerP.buildSpatialIndex2D = false;
        const auto graph = lowerPathsToPatternGraph(rosettePaths->paths, lowerP, limits);
        ok &= require(graph.has_value(), "lowerPathsToPatternGraph for relief failed");
        if (graph) {
            GraphExtrudeParams ext{};
            ext.name = "rosette_carved_relief";
            ext.extrusionDepth = 0.016f;
            ext.includeViaPads = false;
            const auto mesh = extrudePatternGraphRelief(*graph, ext);
            ok &= require(!mesh.vertices.empty() && mesh.indices.size() >= graph->edges.size() * 18u,
                          "extrudePatternGraphRelief failed to extrude lowered SampledPath2D graph");

            GraphExtrudeParams miterExt = ext;
            miterExt.name = "rosette_mitered_relief";
            miterExt.joinMode = ReliefJoinMode::ChamferedMiter;
            miterExt.capOpenTerminals = true;
            miterExt.stampNormalizedArcLengthInUvY = true;
            const auto miterMesh = extrudePatternGraphRelief(*graph, miterExt);
            // Closed cycle of E edges in ChamferedMiter mode emits flat-shaded faces (12*E vertices, 18*E indices)
            // with welded geometric miter cross-sections across consecutive segments and closed seam uv.y == 1.0f.
            bool finiteNormals = !miterMesh.vertices.empty();
            bool hasClosedSeamUvOne = false;
            for (const auto& v : miterMesh.vertices) {
                const float nLen = glm::length(v.normal);
                if (!std::isfinite(nLen) || std::abs(nLen - 1.0f) > 1.0e-3f) finiteNormals = false;
                if (std::abs(v.uv.y - 1.0f) < 1.0e-5f) hasClosedSeamUvOne = true;
            }
            const bool miterCornersWelded =
                miterMesh.vertices.size() >= 16u && mesh.vertices.size() >= 16u &&
                glm::length(miterMesh.vertices[1].position - miterMesh.vertices[12].position) < 1.0e-5f &&
                glm::length(miterMesh.vertices[2].position - miterMesh.vertices[15].position) < 1.0e-5f &&
                glm::length(mesh.vertices[1].position - mesh.vertices[12].position) > 1.0e-5f;
            ok &= require(finiteNormals && hasClosedSeamUvOne && miterCornersWelded &&
                              miterMesh.vertices.size() == mesh.vertices.size() &&
                              miterMesh.indices.size() == graph->edges.size() * 18u,
                          "ChamferedMiter closed-cycle relief failed miter corner welding, seam UV, or normal invariants");
        }
    }

    // 8. Open polyline ChamferedMiter + capOpenTerminals, -0.0f key canonicalization, and direct field admission:
    if (enso1) {
        const auto ensoStroke = generateEnsoStroke(EnsoStrokeParams{}, seed.child("enso-relief"), limits);
        ok &= require(ensoStroke.has_value(), "generateEnsoStroke for miter relief failed");
        if (ensoStroke) {
            const std::array<math2B::SampledPath2D, 1> openPaths{{ensoStroke->path}};
            PathGraphLoweringParams lowerOpen{};
            lowerOpen.buildSpatialIndex2D = false;
            const auto openGraph = lowerPathsToPatternGraph(openPaths, lowerOpen, limits);
            ok &= require(openGraph.has_value(), "lowerPathsToPatternGraph for open Enso stroke failed");
            if (openGraph) {
                GraphExtrudeParams uncapped{};
                uncapped.joinMode = ReliefJoinMode::ChamferedMiter;
                uncapped.includeViaPads = false;
                uncapped.capOpenTerminals = false;
                const auto uncappedMesh = extrudePatternGraphRelief(*openGraph, uncapped);

                GraphExtrudeParams capped = uncapped;
                capped.capOpenTerminals = true;
                const auto cappedMesh = extrudePatternGraphRelief(*openGraph, capped);
                ok &= require(cappedMesh.vertices.size() == uncappedMesh.vertices.size() + 8u &&
                                  cappedMesh.indices.size() == uncappedMesh.indices.size() + 12u,
                              "ChamferedMiter capOpenTerminals did not append exact 2 quad end-caps (+8 verts, +12 indices)");
            }
        }
    }

    // -0.0f vs +0.0f canonicalization in SurfaceBakeKeyBuilder and bakePatternSurface:
    {
        SurfaceBakeKeyBuilder kPos;
        kPos.text("zero-canon");
        kPos.scalar(0.0f);
        SurfaceBakeKeyBuilder kNeg;
        kNeg.text("zero-canon");
        kNeg.scalar(-0.0f);
        ok &= require(std::move(kPos).finish() == std::move(kNeg).finish(),
                      "SurfaceBakeKeyBuilder failed to canonicalize -0.0f and +0.0f");

        WaveInterferenceParams badUnderlay{};
        badUnderlay.domain.min = {-2.0f, -2.0f};
        badUnderlay.domain.max = {2.0f, 2.0f};
        const auto mismatch = bakeRosetteSurface(
            PolarRosetteParams{}, seed.child("bad-underlay"), style, badUnderlay, band, bake, limits);
        ok &= require(!mismatch.has_value() &&
                          mismatch.error().reason == PatternGenerationFailure::InvalidInput,
                      "bakeRosetteSurface failed to reject mismatched underlay domain upfront");

        PatternSurfaceInput badFieldInput{};
        badFieldInput.family = "wave";
        badFieldInput.semanticSha256 = std::string(64u, 'a');
        badFieldInput.field = WaveInterferenceField{}; // termCount == 0, maxCyclesPerUnit == 0
        const auto rejectedField = bakePatternSurface(std::move(badFieldInput), bake, limits);
        ok &= require(!rejectedField.has_value() &&
                          rejectedField.error().reason == PatternGenerationFailure::InvalidInput,
                      "bakePatternSurface failed to reject uninitialized direct WaveInterferenceField");
    }

    // GyroidSlice surface bake smoke test:
    {
        WaveInterferenceParams gyroidP{};
        gyroidP.preset = WavePreset::GyroidSlice;
        gyroidP.gyroidNormal = {1.0f, 1.0f, 1.0f};
        gyroidP.gyroidCycles = 3.5f;
        gyroidP.gyroidSliceOffset = 0.4f;
        const auto gyroidBake = bakeWaveSurface(gyroidP, seed.child("gyroid"), style, band, bake, limits);
        ok &= require(gyroidBake.has_value() && gyroidBake->textures.baseColor != nullptr,
                      "bakeWaveSurface failed on WavePreset::GyroidSlice");
    }

    return ok;
}

} // namespace

int main() {
    if (!testToksvigTextureBakerAndSha256() ||
        !testGeometryAndFull3ClassSceneCompilation() ||
        !testContemplativePatternSurfaceBakersAndReliefExtrusion()) {
        return 1;
    }
    std::cout << "proc2B surfaces + geometry L0-L3 + contemplative pattern bakers tests: OK\n";
    return 0;
}
