#include "mgfx/procedural2B/worlds/CompositionPipeline.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <sstream>
#include <iomanip>

#include "FlowStudyDiagnostics.h"
#include "PreparedFlowMotif.h"

#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/geometry/ReliefExtruder.h"
#include "mgfx/procedural2B/geometry/TubeSweeper.h"
#include "mgfx/procedural2B/patterns/EnsoStroke.h"
#include "mgfx/procedural2B/patterns/PathGraphBridge.h"
#include "mgfx/procedural2B/surfaces/PatternSurfaceAdapter.h"
#include "mgfx/procedural2B/surfaces/SculpturalLightBaker.h"

namespace mgfx::procedural2B::worlds {
namespace {

// These are realization choices, not pattern semantics. Each aggregate
// ceiling covers retained paths, the stroke grid and the baker's scratch.
struct StudyBake {
    patterns::PatternGenerationLimits limits{};
    surfaces::TextureBakeParams bake{};
};

StudyBake ensoProfile(PerformanceTier tier) {
    StudyBake s;
    const bool high = tier == PerformanceTier::High;
    const bool low = tier == PerformanceTier::Low;
    s.limits.maxPathSamples = 4096u;
    s.limits.maxWorkUnits = high ? 32'000'000u : 8'000'000u;
    s.limits.maxWorkingBytes = high ? 16u * 1024u * 1024u : 4u * 1024u * 1024u;
    s.bake.width = s.bake.height = high ? 256u : low ? 64u : 128u;
    s.bake.samplesPerAxis = low || high ? 1u : 2u;
    s.bake.dimensionPolicy = surfaces::TextureDimensionPolicy::RequirePowerOfTwo;
    s.bake.seamlessWrap = false;
    s.bake.maxWorkingBytes = s.limits.maxWorkingBytes;
    return s;
}

// Line art needs 256^2 on every tier so 1-2 cm lines on the 2 m panel span at
// least two texels; the segment grid keeps work far below these ceilings.
StudyBake lineArtProfile(PerformanceTier tier) {
    StudyBake s;
    const bool high = tier == PerformanceTier::High;
    s.limits.maxPathSamples = 16'384u;
    s.limits.maxWorkUnits = high ? 32'000'000u : 16'000'000u;
    s.limits.maxWorkingBytes = high ? 16u * 1024u * 1024u : 12u * 1024u * 1024u;
    s.bake.width = s.bake.height = 256u;
    s.bake.samplesPerAxis = high ? 2u : 1u;
    s.bake.dimensionPolicy = surfaces::TextureDimensionPolicy::RequirePowerOfTwo;
    s.bake.seamlessWrap = false;
    s.bake.maxWorkingBytes = s.limits.maxWorkingBytes;
    return s;
}

[[noreturn]] void throwStudyFailure(std::string_view study, const patterns::PatternGenerationError& error) {
    AdmissionFailure reason = AdmissionFailure::InvalidInput;
    switch (error.reason) {
    case patterns::PatternGenerationFailure::InvalidInput: break;
    case patterns::PatternGenerationFailure::OutputLimit: reason = AdmissionFailure::GeometryBudget; break;
    case patterns::PatternGenerationFailure::WorkLimit:
    case patterns::PatternGenerationFailure::ScratchLimit: reason = AdmissionFailure::ScratchBudget; break;
    }
    throw GenerationAdmissionError(reason, std::string(study) + " study: " + error.message);
}

struct StudyLook {
    math::vec3 horizon{0.42f, 0.43f, 0.44f};
    math::vec3 zenith{0.30f, 0.32f, 0.35f};
    math::vec3 ground{0.22f, 0.21f, 0.20f};
    float worldRadiance = 0.72f;
    float keyRadiance = 0.8f;
    // Texture-driven metal/roughness for maki-e studies; Enso keeps its
    // original material factors.
    bool textureDrivenMetal = false;
};

CompiledWorld panelWorld(const WorldPlan& plan, std::string_view study,
                         const surfaces::PatternSurfaceBake& baked, const StudyBake& profile,
                         float maxChordError, const StudyLook& look) {
    const std::string name(study);
    // SceneCompiler hashes this world identity as well as the actual texture
    // payloads, binding both requested pattern and its realized bake to the
    // domain receipt. Texture debug URIs themselves are not content identity.
    SceneCompiler compiler("pattern-study/" + name + "-v1/" + baked.semanticSha256 + "/" +
                           baked.realizationSha256,
                           plan.intent.seed, plan.policy.budget, plan.policy.compiler);
    // Periodic tiles sample with wrap so edge mips filter across the true seam.
    const auto textures = surfaces::registerBakedTextures(
        compiler, "procedural2B://pattern-study/" + name, baked.textures, profile.bake.seamlessWrap);
    if (textures.baseColorTex == scene::kNoTexture || textures.normalTex == scene::kNoTexture ||
        textures.ormTex == scene::kNoTexture)
        throw GenerationAdmissionError(AdmissionFailure::TextureBudget, name + " study textures exceed budget");

    SemanticMaterialSpec material{};
    material.name = name + "_study_surface";
    material.role = SemanticMaterialRole::ArchitecturalBackdrop;
    material.baseColorTex = textures.baseColorTex;
    material.normalTex = textures.normalTex;
    material.metallicRoughnessTex = textures.ormTex;
    material.occlusionTex = textures.ormTex;
    if (look.textureDrivenMetal) {
        material.metallicFactor = 1.0f;
        material.roughnessFactor = 1.0f;
    }
    const auto mat = compiler.addSemanticMaterial(material);

    // A closed, shallow box gives placement validation a real solid; its +Z
    // face has [0,1]^2 UVs and faces the fixed Front inspection camera.
    auto panel = geometry::buildArchitecturalBox(name + "_study_panel", {1.0f, 1.0f, 0.025f},
        {0.0f, plan.layout.floorY + 1.35f, plan.layout.centerZ - 3.0f}, 0.5f);
    surfaces::bakeSculpturalVertexLighting(panel, plan.layout.lightRig, plan.policy.budget.tier,
                                          SemanticMaterialRole::ArchitecturalBackdrop);
    const auto mesh = compiler.addMesh(std::move(panel), false, false);
    compiler.addObject(name + "_study_panel", mesh, mat, math::mat4(1.0f), false);

    pbr::Atmosphere atmosphere{};
    atmosphere.horizonTint = look.horizon;
    atmosphere.zenithTint = look.zenith;
    atmosphere.groundTint = look.ground;
    atmosphere.worldRadiance = look.worldRadiance;
    compiler.setAtmosphere(atmosphere);
    pbr::LightDescriptor light{};
    light.kind = pbr::LightKind::Directional;
    light.positionOrDirection = -plan.layout.lightRig.keyDirection;
    light.color = plan.layout.lightRig.keyColor;
    light.radiance = look.keyRadiance;
    light.isStatic = true;
    light.label = "pattern_study_key";
    compiler.addPunctualLight(light);

    auto world = compiler.finalize(nullptr);
    DomainRealization realization{};
    realization.patternTileResolution = profile.bake.width;
    realization.maxChordError = maxChordError;
    world.realization = realization;
    // Diagnostic counters describe this invocation (including cache hits), not
    // scene content. The content receipt was sealed above from producer and
    // realized payload identities, independently of these runtime counters.
    world.scene.metadata["proc2B.pattern_study"] = name;
    world.scene.metadata["proc2B.pattern_samples"] = std::to_string(baked.stats.pathSamples);
    world.scene.metadata["proc2B.pattern_work"] = std::to_string(baked.stats.workUnits);
    world.scene.metadata["proc2B.pattern_working_bytes"] = std::to_string(baked.stats.workingBytes);
    return world;
}

float pitchOf(const StudyBake& profile, const math2B::PatternDomain2D& domain) {
    const auto span = domain.max - domain.min;
    return std::max(span.x / static_cast<float>(profile.bake.width), span.y / static_cast<float>(profile.bake.height));
}

// Gold maki-e lines on dark lacquer: metal and roughness come from the bake.
surfaces::PatternSurfaceStyle makiE(math::vec3 lacquer) {
    surfaces::PatternSurfaceStyle style;
    style.backgroundLinear = lacquer;
    style.backgroundRoughness = 0.22f;
    style.strokeLinear = {0.92f, 0.70f, 0.32f};
    style.strokeRoughness = 0.30f;
    style.strokeMetallic = 1.0f;
    style.strokeHeight = 0.0008f;
    style.edgeSoftness = 0.004f;
    return style;
}

StudyLook warmGallery() {
    StudyLook look;
    look.horizon = {0.40f, 0.37f, 0.33f};
    look.zenith = {0.24f, 0.25f, 0.28f};
    look.ground = {0.16f, 0.14f, 0.12f};
    look.worldRadiance = 0.65f;
    look.keyRadiance = 0.95f;
    look.textureDrivenMetal = true;
    return look;
}

CompiledWorld ensoStudy(const WorldPlan& plan, core::TaskGraph* workers, surfaces::SurfaceBakeCache* cache) {
    const auto profile = ensoProfile(plan.policy.budget.tier);
    patterns::EnsoStrokeParams params{};
    const auto seed = SeedTree(plan.intent.seed).child("pattern-study-enso-v1");
    auto baked = surfaces::bakeEnsoSurface(params, seed, surfaces::PatternSurfaceStyle{}, profile.bake,
                                           profile.limits, workers, cache);
    if (!baked) throwStudyFailure("enso", baked.error());
    return panelWorld(plan, "enso", *baked, profile, params.maxChordError, StudyLook{});
}

// Chladni-like sand on a vibrating plate: pale sand gathers along constant-width
// nodal lines of a periodic standing-wave field; antinodes keep a faint sheen.
CompiledWorld sandStudy(const WorldPlan& plan, core::TaskGraph* workers, surfaces::SurfaceBakeCache* cache) {
    auto profile = lineArtProfile(plan.policy.budget.tier);
    profile.bake.seamlessWrap = true; // honest: integer-cycle field, no strokes
    patterns::WaveInterferenceParams params{};
    params.preset = patterns::WavePreset::NodalPlate;
    const float pitch = pitchOf(profile, params.domain);
    surfaces::PatternSurfaceStyle plate;
    plate.backgroundLinear = {0.085f, 0.082f, 0.080f};
    plate.backgroundRoughness = 0.42f;
    surfaces::FieldBandStyle sand;
    sand.bandLinear = {0.70f, 0.64f, 0.52f};
    sand.bandRoughness = 0.95f;
    sand.bandHeight = 0.002f;
    sand.halfWidth = std::max(0.018f, pitch);
    sand.edgeSoftness = std::max(0.006f, 0.5f * pitch);
    sand.antinodeShade = 0.35f;
    const auto seed = SeedTree(plan.intent.seed).child("pattern-study-sand-v1");
    auto baked = surfaces::bakeWaveSurface(params, seed, plate, sand, profile.bake, profile.limits, workers, cache);
    if (!baked) throwStudyFailure("sand", baked.error());
    StudyLook look;
    look.horizon = {0.36f, 0.38f, 0.42f};
    look.zenith = {0.22f, 0.25f, 0.30f};
    look.keyRadiance = 0.9f;
    return panelWorld(plan, "sand", *baked, profile, 0.0f, look);
}

// Lotus Resonance: alternating petal rings in ink on pale stone, over a faint
// octagonal quasicrystal whose 8-fold symmetry matches the petal count.
CompiledWorld lotusStudy(const WorldPlan& plan, core::TaskGraph* workers, surfaces::SurfaceBakeCache* cache) {
    const auto profile = lineArtProfile(plan.policy.budget.tier);
    patterns::PolarRosetteParams rosette{};
    patterns::WaveInterferenceParams underlay{};
    underlay.preset = patterns::WavePreset::Quasicrystal;
    underlay.quasiDirections = 4u;
    underlay.quasiCycles = 6.0f;
    surfaces::PatternSurfaceStyle ink;
    ink.backgroundLinear = {0.62f, 0.58f, 0.50f};
    ink.backgroundRoughness = 0.85f;
    ink.strokeLinear = {0.030f, 0.040f, 0.070f};
    ink.strokeRoughness = 0.55f;
    ink.strokeHeight = 0.0012f;
    ink.edgeSoftness = std::max(0.006f, 0.5f * pitchOf(profile, rosette.domain));
    surfaces::FieldBandStyle faint;
    faint.bandLinear = {0.71f, 0.67f, 0.59f};
    faint.bandRoughness = 0.80f;
    faint.bandHeight = 0.0004f;
    faint.halfWidth = 0.010f;
    faint.edgeSoftness = 0.006f;
    faint.opacity = 0.35f;
    faint.antinodeShade = 0.04f;
    const auto seed = SeedTree(plan.intent.seed).child("pattern-study-lotus-v1");
    auto baked = surfaces::bakeRosetteSurface(rosette, seed, ink, underlay, faint, profile.bake,
                                              profile.limits, workers, cache);
    if (!baked) throwStudyFailure("lotus", baked.error());
    StudyLook look;
    look.horizon = {0.44f, 0.42f, 0.40f};
    return panelWorld(plan, "lotus", *baked, profile, rosette.maxChordError, look);
}

// Quiet Lattice: calm nested echoes of one closed 3:2 Lissajous curve, gold on
// oxblood lacquer.
CompiledWorld latticeStudy(const WorldPlan& plan, core::TaskGraph* workers, surfaces::SurfaceBakeCache* cache) {
    const auto profile = lineArtProfile(plan.policy.budget.tier);
    patterns::HarmonicCurvesParams params{};
    params.mode = patterns::HarmonicMode::Lissajous;
    params.termsPerAxis = 1u;
    params.x[0] = {0.40f, 3.0f, 0.0f, 0.0f};
    params.y[0] = {0.40f, 2.0f, 1.5707963f, 0.0f};
    params.echoes = 4u;
    params.echoScale = 0.84f;
    params.halfWidth = 0.010f;
    const auto seed = SeedTree(plan.intent.seed).child("pattern-study-lattice-v1");
    auto baked = surfaces::bakeHarmonicSurface(params, seed, makiE({0.035f, 0.012f, 0.010f}), profile.bake,
                                               profile.limits, workers, cache);
    if (!baked) throwStudyFailure("lattice", baked.error());
    return panelWorld(plan, "lattice", *baked, profile, params.maxChordError, warmGallery());
}

// Harmonograph: a damped two-pendulum trace whose gold line thins as the
// pendulums lose energy, on near-black green lacquer.
CompiledWorld harmonographStudy(const WorldPlan& plan, core::TaskGraph* workers, surfaces::SurfaceBakeCache* cache) {
    const auto profile = lineArtProfile(plan.policy.budget.tier);
    patterns::HarmonicCurvesParams params{};
    const auto seed = SeedTree(plan.intent.seed).child("pattern-study-harmonograph-v1");
    auto baked = surfaces::bakeHarmonicSurface(params, seed, makiE({0.012f, 0.020f, 0.018f}), profile.bake,
                                               profile.limits, workers, cache);
    if (!baked) throwStudyFailure("harmonograph", baked.error());
    return panelWorld(plan, "harmonograph", *baked, profile, params.maxChordError, warmGallery());
}

// River of One Field: divergence-free curl-noise streamlines with spacing
// inhibition in sumi-indigo ink over a faint lattice-ripple water underlay.
CompiledWorld riverStudy(const WorldPlan& plan, core::TaskGraph* workers, surfaces::SurfaceBakeCache* cache) {
    const auto profile = lineArtProfile(plan.policy.budget.tier);
    patterns::FlowLinesParams flow{};
    patterns::WaveInterferenceParams underlay{};
    underlay.preset = patterns::WavePreset::LatticeRipple;
    underlay.maxMode = 3u;
    underlay.rippleTerms = 4u;
    surfaces::PatternSurfaceStyle ink;
    ink.backgroundLinear = {0.60f, 0.56f, 0.48f};
    ink.backgroundRoughness = 0.84f;
    ink.strokeLinear = {0.032f, 0.048f, 0.068f};
    ink.strokeRoughness = 0.52f;
    ink.strokeHeight = 0.0011f;
    ink.edgeSoftness = std::max(0.006f, 0.5f * pitchOf(profile, flow.domain));
    surfaces::FieldBandStyle ripple;
    ripple.bandLinear = {0.68f, 0.64f, 0.56f};
    ripple.bandRoughness = 0.78f;
    ripple.bandHeight = 0.0004f;
    ripple.halfWidth = 0.012f;
    ripple.edgeSoftness = 0.006f;
    ripple.opacity = 0.28f;
    ripple.antinodeShade = 0.05f;
    const auto seed = SeedTree(plan.intent.seed).child("pattern-study-river-v1");
    auto baked = surfaces::bakeFlowSurface(flow, seed, ink, underlay, ripple, profile.bake,
                                           profile.limits, workers, cache);
    if (!baked) throwStudyFailure("river", baked.error());
    StudyLook look;
    look.horizon = {0.41f, 0.43f, 0.44f};
    return panelWorld(plan, "river", *baked, profile, flow.stepLength * 0.25f, look);
}

// Mineral Memory: Jacobian-chained domain-warped agate/topographic iso-contours
// extracted via Marching Squares in gold maki-e on deep slate lacquer.
CompiledWorld mineralStudy(const WorldPlan& plan, core::TaskGraph* workers, surfaces::SurfaceBakeCache* cache) {
    const auto profile = lineArtProfile(plan.policy.budget.tier);
    patterns::StrataContoursParams strata{};
    const auto seed = SeedTree(plan.intent.seed).child("pattern-study-mineral-v1");
    auto baked = surfaces::bakeStrataSurface(strata, seed, makiE({0.018f, 0.020f, 0.026f}),
                                             std::nullopt, surfaces::FieldBandStyle{}, profile.bake,
                                             profile.limits, workers, cache);
    if (!baked) throwStudyFailure("mineral", baked.error());
    return panelWorld(plan, "mineral", *baked, profile, 2.0f / static_cast<float>(strata.gridX), warmGallery());
}

// An isolated two-meter panel: the gyroid is baked into the backing while the
// closed rosette paths become real, raised chamfered geometry. Both use the
// same local [-1,1] frame, so the graph is translated only at object placement.
CompiledWorld gyroidRosetteStudy(const WorldPlan& plan, core::TaskGraph* workers,
                                surfaces::SurfaceBakeCache* cache) {
    constexpr std::size_t maxSamples = 2048u;
    // Each closed path has one edge per sample. Reserving five quads per edge
    // covers the three visible relief faces with headroom, plus the backing.
    SceneCompiler admission("pattern-study/gyroid-rosette-admission-v1", plan.intent.seed,
                            plan.policy.budget, plan.policy.compiler);
    admission.checkMeshCapacity(24u + maxSamples * 20u, 36u + maxSamples * 30u);

    auto profile = lineArtProfile(plan.policy.budget.tier);
    profile.bake.width = profile.bake.height =
        std::min(profile.bake.width, plan.policy.budget.baseTileResolution);
    if (profile.bake.width < 128u)
        throw GenerationAdmissionError(AdmissionFailure::TextureBudget,
            "gyroid-rosette requires a base tile resolution of at least 128");

    // The bake and geometry phases share a bounded payload envelope even though
    // the bake finishes first: its output remains live during graph extrusion.
    // Charge three copies of the maximum mesh for vector growth/transient moves,
    // and reserve 4 MiB for retained paths, graph and extruder topology scratch.
    // Allocator, task, cache-owner and driver overhead are outside this estimate;
    // retained scene and replacement overlap have separate admission checks.
    constexpr std::uint64_t studyEnvelope = 40ull * 1024ull * 1024ull;
    constexpr std::uint64_t geometryScratch = 4ull * 1024ull * 1024ull;
    constexpr std::uint64_t vertices = 24u + maxSamples * 20u;
    constexpr std::uint64_t indices = 36u + maxSamples * 30u;
    constexpr std::uint64_t geometryBytes = vertices * sizeof(scene::Vertex) +
                                             indices * sizeof(std::uint32_t);
    if (profile.limits.maxWorkingBytes + geometryScratch + 3u * geometryBytes > studyEnvelope)
        throw GenerationAdmissionError(AdmissionFailure::ScratchBudget,
            "gyroid-rosette working envelope exceeded");

    // Reserve a shared allowance for rosette sampling, graph lowering and the
    // bounded linear extrusion over at most 2048 edges before admitting bake
    // work. These declared units are a ceiling, not measured CPU operations.
    constexpr std::uint64_t rosetteWorkReserve = maxSamples;
    constexpr std::uint64_t graphWorkReserve = 2u * maxSamples;
    constexpr std::uint64_t extrusionWorkReserve = 1'000'000u;
    constexpr std::uint64_t geometryWorkReserve =
        rosetteWorkReserve + graphWorkReserve + extrusionWorkReserve;
    if (profile.limits.maxWorkUnits <= geometryWorkReserve)
        throw GenerationAdmissionError(AdmissionFailure::ScratchBudget,
            "gyroid-rosette work allowance exhausted");
    profile.limits.maxWorkUnits -= geometryWorkReserve;
    patterns::WaveInterferenceParams wave{};
    wave.preset = patterns::WavePreset::GyroidSlice;
    surfaces::PatternSurfaceStyle stone{};
    stone.backgroundLinear = {0.075f, 0.105f, 0.12f};
    stone.backgroundRoughness = 0.82f;
    surfaces::FieldBandStyle bands{};
    bands.bandLinear = {0.25f, 0.37f, 0.35f};
    bands.bandRoughness = 0.7f;
    bands.bandHeight = 0.0007f;
    bands.halfWidth = 0.018f;
    // At 128 texels over two meters one sample spans 0.015625 m.
    bands.edgeSoftness = std::max(0.008f, pitchOf(profile, wave.domain));
    bands.opacity = 0.7f;
    const auto seed = SeedTree(plan.intent.seed).child("pattern-study-gyroid-rosette-v1");
    auto baked = surfaces::bakeWaveSurface(wave, seed.child("gyroid"), stone, bands,
                                           profile.bake, profile.limits, workers, cache);
    if (!baked) throwStudyFailure("gyroid-rosette", baked.error());

    patterns::PolarRosetteParams rosette{};
    // Positive harmonics sharpen lotus tips; the negative ring makes sakura
    // clefts, deliberately mixing the two lobe styles in this study.
    rosette.rings[0].tipHarmonic = 0.28f;
    rosette.rings[1].tipHarmonic = -0.30f;
    rosette.rings[2].tipHarmonic = 0.18f;
    patterns::PatternGenerationLimits geometryLimits{};
    geometryLimits.maxPathSamples = maxSamples;
    geometryLimits.maxWorkUnits = rosetteWorkReserve;
    geometryLimits.maxWorkingBytes = geometryScratch;
    auto paths = patterns::generatePolarRosette(rosette, seed.child("rosette"), geometryLimits);
    if (!paths) throwStudyFailure("gyroid-rosette", paths.error());
    patterns::PathGraphLoweringParams lowering{};
    lowering.graphId = seed.child("rosette").key();
    lowering.units = math2B::PatternGraphUnits::Meters;
    lowering.buildSpatialIndex2D = false;
    geometryLimits.maxWorkUnits = graphWorkReserve;
    auto graph = patterns::lowerPathsToPatternGraph(paths->paths, lowering, geometryLimits);
    if (!graph) throwStudyFailure("gyroid-rosette", graph.error());
    if (graph->nodes.size() != paths->stats.pathSamples ||
        graph->edges.size() != paths->stats.pathSamples || graph->edges.size() > maxSamples)
        throw GenerationAdmissionError(AdmissionFailure::GeometryBudget, "gyroid-rosette topology exceeds reservation");

    SceneCompiler compiler("pattern-study/gyroid-rosette-v1/" + baked->semanticSha256 + "/" +
                           baked->realizationSha256, plan.intent.seed, plan.policy.budget,
                           plan.policy.compiler);
    const auto textures = surfaces::registerBakedTextures(
        compiler, "procedural2B://pattern-study/gyroid-rosette", baked->textures, false);
    if (textures.baseColorTex == scene::kNoTexture || textures.normalTex == scene::kNoTexture ||
        textures.ormTex == scene::kNoTexture)
        throw GenerationAdmissionError(AdmissionFailure::TextureBudget, "gyroid-rosette textures exceed budget");
    SemanticMaterialSpec backing{};
    backing.name = "gyroid_rosette_backing";
    backing.role = SemanticMaterialRole::PrimaryDielectric;
    backing.baseColorTex = textures.baseColorTex;
    backing.normalTex = textures.normalTex;
    backing.metallicRoughnessTex = textures.ormTex;
    backing.occlusionTex = textures.ormTex;
    backing.roughnessFactor = 1.0f;
    const auto backingMat = compiler.addSemanticMaterial(backing);
    SemanticMaterialSpec relief{};
    relief.name = "gyroid_rosette_relief";
    relief.role = SemanticMaterialRole::PrimaryDielectric;
    relief.baseColorFactor = {0.82f, 0.66f, 0.40f, 1.0f};
    relief.roughnessFactor = 0.48f;
    const auto reliefMat = compiler.addSemanticMaterial(relief);

    const float y = plan.layout.floorY + 1.35f;
    const float z = plan.layout.centerZ - 3.0f;
    auto panel = geometry::buildArchitecturalBox("gyroid_rosette_panel", {1.0f, 1.0f, 0.025f},
                                                  {0.0f, y, z}, 0.5f);
    surfaces::bakeSculpturalVertexLighting(panel, plan.layout.lightRig, plan.policy.budget.tier,
                                          SemanticMaterialRole::PrimaryDielectric);
    const auto panelMesh = compiler.addMesh(std::move(panel), false, false);
    compiler.addObject("gyroid_rosette_panel", panelMesh, backingMat, math::mat4(1.0f), false);
    geometry::GraphExtrudeParams extrusion{};
    extrusion.name = "gyroid_rosette_chamfered";
    extrusion.extrusionDepth = 0.018f;
    extrusion.includeViaPads = false;
    extrusion.joinMode = geometry::ReliefJoinMode::ChamferedMiter;
    extrusion.maxMiterRatio = 2.0f;
    auto mesh = geometry::extrudePatternGraphRelief(*graph, extrusion);
    const auto reliefMesh = compiler.addMesh(std::move(mesh), false, false);
    math::mat4 frame(1.0f);
    frame[3] = math::vec4(0.0f, y, z + 0.025f, 1.0f);
    compiler.addObject("gyroid_rosette_relief", reliefMesh, reliefMat, frame, false);

    pbr::Atmosphere atmosphere{};
    atmosphere.horizonTint = {0.36f, 0.39f, 0.39f};
    atmosphere.zenithTint = {0.22f, 0.26f, 0.29f};
    atmosphere.groundTint = {0.16f, 0.17f, 0.16f};
    atmosphere.worldRadiance = 0.72f;
    compiler.setAtmosphere(atmosphere);
    pbr::LightDescriptor light{};
    light.kind = pbr::LightKind::Directional;
    light.positionOrDirection = -plan.layout.lightRig.keyDirection;
    light.color = plan.layout.lightRig.keyColor;
    light.radiance = 0.9f;
    light.isStatic = true;
    light.label = "pattern_study_key";
    compiler.addPunctualLight(light);
    auto world = compiler.finalize(nullptr);
    DomainRealization realized{};
    realized.patternTileResolution = profile.bake.width;
    realized.maxChordError = rosette.maxChordError;
    world.realization = realized;
    world.scene.metadata["proc2B.pattern_study"] = "gyroid-rosette";
    world.scene.metadata["proc2B.pattern_samples"] = std::to_string(paths->stats.pathSamples);
    world.scene.metadata["proc2B.pattern_work"] = "bake:" + std::to_string(baked->stats.workUnits) +
        ",rosette:" + std::to_string(paths->stats.workUnits) +
        ",graph:" + std::to_string(graph->nodes.size() + graph->edges.size()) +
        ",extrusion-reserve:" + std::to_string(extrusionWorkReserve);
    world.scene.metadata["proc2B.pattern_working_bytes"] = "bake:" + std::to_string(baked->stats.workingBytes) +
        ",reserved-envelope:" + std::to_string(studyEnvelope);
    return world;
}

CompiledWorld flowRealizationStudy(const WorldPlan& plan, core::TaskGraph* workers,
                                   surfaces::SurfaceBakeCache* cache) {
    const auto mode = plan.intent.realization;
    const bool triptych = mode == PatternRealization::Triptych;
    const bool texture = triptych || mode == PatternRealization::Texture;
    const bool relief = triptych || mode == PatternRealization::Relief;
    const bool polylineTube = mode == PatternRealization::TubePolyline;
    const bool tube = triptych || mode == PatternRealization::Tube || polylineTube;
    if (!texture && !relief && !tube)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "unknown flow realization");

    // 3*3*(48+1) = 441 samples, at most 432 edges. Geometry
    // reservation includes every backing and all selected outputs before any
    // generator allocation. Fixed two spline subdivisions give at most two
    // rings per edge plus one per path; eight sides and two caps per path.
    constexpr std::size_t maxPaths = kPreparedFlowMaxPaths, maxSamples = kPreparedFlowMaxSamples,
                          maxEdges = kPreparedFlowMaxEdges;
    const std::size_t panels = triptych ? 3u : 1u;
    const std::size_t rings = maxEdges * 2u + maxPaths;
    const std::size_t vertices = panels * 24u + (relief ? maxEdges * 20u : 0u) +
        (tube ? rings * 9u + maxPaths * 2u : 0u);
    const std::size_t indices = panels * 36u + (relief ? maxEdges * 30u : 0u) +
        (tube ? maxEdges * 2u * 8u * 6u + maxPaths * 2u * 8u * 3u : 0u);
    SceneCompiler admission("pattern-study/flow-realizations-admission-v1",
                            plan.intent.seed, plan.policy.budget, plan.policy.compiler);
    admission.checkMeshCapacity(vertices, indices);

    // The local 20 MiB payload envelope reserves 12 MiB for the baker's
    // admitted paths/grid/float mips and 8 MiB for the simultaneously live
    // source/copy, graph, provenance, relief adjacency/chain scratch, spline
    // frames and fixed-size output bounds above. Compiler and native adoption
    // separately admit retained scene data and old/new overlap. Allocator,
    // task, cache-owner and driver overhead are not measured by this envelope.
    constexpr std::uint64_t bakeEnvelope = kPreparedFlowWorkingBytes;
    constexpr std::uint64_t studyEnvelope = 20ull * 1024ull * 1024ull;
    const std::uint64_t geometryBytes = vertices * sizeof(scene::Vertex) + indices * sizeof(std::uint32_t);
    // Tube vectors grow geometrically, and reserve can temporarily hold the
    // old and new buffers together; charge three times the complete geometry
    // bound plus 2 MiB of topology, paths, provenance and algorithm scratch.
    if (3u * geometryBytes + 2ull * 1024ull * 1024ull > studyEnvelope - bakeEnvelope)
        throw GenerationAdmissionError(AdmissionFailure::ScratchBudget, "flow study working envelope exceeded");

    patterns::PatternGenerationLimits limits{};
    limits.maxPathSamples = maxSamples;
    limits.maxWorkUnits = kPreparedFlowMaxWorkUnits;
    limits.maxWorkingBytes = bakeEnvelope;
    auto prepared = prepareFlowMotif(plan.intent.seed);
    const auto& motif = prepared.semanticSha256;
    const auto& provenance = prepared.provenance;
    const auto nodes = prepared.nodeCount;
    const auto edges = prepared.edgeCount;
    SceneCompiler compiler(std::string(polylineTube
                               ? "pattern-study/flow-realizations-polyline-v1/"
                               : "pattern-study/flow-realizations-v1/") + motif + "/" +
                           std::to_string(static_cast<unsigned>(mode)),
                           plan.intent.seed, plan.policy.budget, plan.policy.compiler);

    surfaces::PatternSurfaceStyle style{};
    style.backgroundLinear = {0.60f, 0.56f, 0.48f};
    style.backgroundRoughness = 0.84f;
    style.strokeLinear = {0.032f, 0.048f, 0.068f};
    style.strokeRoughness = 0.52f;
    style.strokeHeight = 0.0011f;
    // At 256 texels across two meters the baker requires at least one texel
    // of fringe (0.0078125 m).
    style.edgeSoftness = 0.008f;
    surfaces::TextureBakeParams bake{};
    bake.width = bake.height = 256u;
    bake.samplesPerAxis = 1u;
    bake.dimensionPolicy = surfaces::TextureDimensionPolicy::RequirePowerOfTwo;
    bake.seamlessWrap = false;
    bake.maxWorkingBytes = bakeEnvelope;

    SemanticMaterialSpec backing{};
    backing.name = "flow_stone";
    backing.role = SemanticMaterialRole::PrimaryDielectric;
    backing.baseColorFactor = {style.backgroundLinear, 1.0f};
    backing.roughnessFactor = style.backgroundRoughness;
    const auto backingMat = compiler.addSemanticMaterial(backing);
    SemanticMaterialSpec ink{};
    ink.name = "flow_ink";
    ink.role = SemanticMaterialRole::PrimaryDielectric;
    ink.baseColorFactor = {style.strokeLinear, 1.0f};
    ink.roughnessFactor = style.strokeRoughness;
    const auto inkMat = compiler.addSemanticMaterial(ink);
    scene::MaterialIndex textureMat = backingMat;
    std::uint64_t bakeWork = 0u, bakeBytes = 0u;
    if (texture) {
        surfaces::PatternSurfaceInput input{};
        input.family = "flow-realizations-v1";
        input.semanticSha256 = motif;
        input.domain = prepared.domain;
        input.strokes = prepared.paths; // accounted owning copy; immutable through worker drain
        input.style = style;
        // Reserve a separate bounded topology/sweep/relief work allowance;
        // the baker charges the remainder after generation's declared work.
        constexpr std::uint64_t geometryWorkReserve = 1'000'000u;
        if (prepared.stats.workUnits > limits.maxWorkUnits - geometryWorkReserve)
            throw GenerationAdmissionError(AdmissionFailure::ScratchBudget, "flow study work allowance exhausted");
        auto bakeLimits = limits;
        bakeLimits.maxWorkUnits -= prepared.stats.workUnits + geometryWorkReserve;
        auto baked = surfaces::bakePatternSurface(std::move(input), bake, bakeLimits, workers, cache);
        if (!baked) throwStudyFailure("flow-realizations", baked.error());
        bakeWork = baked->stats.workUnits;
        bakeBytes = baked->stats.workingBytes;
        const auto textures = surfaces::registerBakedTextures(compiler,
            "procedural2B://pattern-study/flow-realizations", baked->textures, false);
        if (textures.baseColorTex == scene::kNoTexture || textures.normalTex == scene::kNoTexture ||
            textures.ormTex == scene::kNoTexture)
            throw GenerationAdmissionError(AdmissionFailure::TextureBudget, "flow study textures exceed budget");
        SemanticMaterialSpec surface{};
        surface.name = "flow_texture";
        surface.role = SemanticMaterialRole::PrimaryDielectric;
        surface.baseColorTex = textures.baseColorTex;
        surface.normalTex = textures.normalTex;
        surface.metallicRoughnessTex = textures.ormTex;
        surface.occlusionTex = textures.ormTex;
        surface.roughnessFactor = 1.0f;
        textureMat = compiler.addSemanticMaterial(surface);
    }

    const float panelY = plan.layout.floorY + 1.35f;
    const float panelZ = plan.layout.centerZ - 3.0f;
    const auto addPanel = [&](const char* name, float x, scene::MaterialIndex material) {
        auto panel = geometry::buildArchitecturalBox(name, {1.0f, 1.0f, 0.025f},
                                                       {x, panelY, panelZ}, 0.5f);
        // Front face: UV (0,0) -> local (-1,-1), UV (1,1) -> (+1,+1).
        // This verifies CPU geometry; image upload and sampled pixels remain a
        // separate native visual check.
        if (panel.vertices.size() < 4u ||
            panel.vertices[0].position != math::vec3(x - 1.0f, panelY - 1.0f, panelZ + 0.025f) ||
            panel.vertices[2].position != math::vec3(x + 1.0f, panelY + 1.0f, panelZ + 0.025f) ||
            panel.vertices[0].uv != math::vec2(0.0f, 0.0f) || panel.vertices[2].uv != math::vec2(1.0f, 1.0f) ||
            panel.vertices[0].normal != math::vec3(0.0f, 0.0f, 1.0f))
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "flow panel attachment frame mismatch");
        const auto mesh = compiler.addMesh(std::move(panel), false, false);
        compiler.addObject(name, mesh, material, math::mat4(1.0f), false);
    };
    if (texture) addPanel("flow_texture_panel", triptych ? -2.25f : 0.0f, textureMat);
    if (relief) addPanel("flow_relief_panel", 0.0f, backingMat);
    if (tube) addPanel("flow_tube_panel", triptych ? 2.25f : 0.0f, backingMat);

    std::optional<flow_study_diagnostics::Alignment> alignment;
    if (relief || tube) {
        patterns::PathGraphLoweringParams lowering{};
        lowering.units = math2B::PatternGraphUnits::Meters;
        lowering.buildSpatialIndex2D = false;
        auto graph = patterns::lowerPathsToPatternGraph(prepared.paths, lowering, limits);
        if (!graph) throwStudyFailure("flow-realizations", graph.error());
        if (graph->nodes.size() != nodes || graph->edges.size() != edges)
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "flow graph omitted source topology");
        try {
            flow_study_diagnostics::verifyGraph(prepared.paths, *graph);
        } catch (const std::invalid_argument& error) {
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, error.what());
        }
        // Local XY is world +X/+Y; U cross V = +Z, facing the front camera.
        // The local graph receives this translation exactly once at the object.
        const auto frame = [&](float x) {
            math::mat4 transform(1.0f);
            transform[3] = math::vec4(x, panelY, panelZ + 0.025f, 1.0f);
            return transform;
        };
        if (relief) {
            geometry::GraphExtrudeParams p{};
            p.name = "flow_joined_relief";
            p.extrusionDepth = 0.012f;
            p.includeViaPads = false;
            p.joinMode = geometry::ReliefJoinMode::ChamferedMiter;
            p.maxMiterRatio = 2.0f;
            p.capOpenTerminals = true;
            auto mesh = geometry::extrudePatternGraphRelief(*graph, p);
            // Each open chain emits one cap at each end and three quads per
            // source edge; the graph check above proves source correspondence.
            const auto quads = edges * 3u + prepared.paths.size() * 2u;
            if (mesh.vertices.size() != quads * 4u || mesh.indices.size() != quads * 6u)
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "flow relief omitted edges or caps");
            const auto index = compiler.addMesh(std::move(mesh), false, false);
            compiler.addObject("flow_relief", index, inkMat, frame(0.0f), false);
        }
        if (tube) {
            geometry::TubeSweepParams p{};
            p.name = "flow_tubes";
            p.radialSegments = 8u;
            p.splineSubdivisions = 2u;
            // New opt-in realization only. The spline baseline intentionally
            // remains available for its smoother, less source-faithful shape.
            p.centerlineMode = polylineTube ? math2B::SplineCenterlineMode::Polyline
                                          : math2B::SplineCenterlineMode::CatmullRom;
            p.maxChordError = 0.0f;
            p.minRadius = 0.001f;
            p.rootFlareScale = 0.0f;
            p.fluteAmplitude = 0.0f;
            p.bambooInternodeLength = 0.0f;
            p.admissionCompiler = &compiler;
            auto mesh = geometry::sweepPatternGraph(*graph, p);
            try {
                alignment = flow_study_diagnostics::measureTube(prepared.paths, *graph, mesh,
                                                                p.centerlineMode);
            } catch (const std::invalid_argument& error) {
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, error.what());
            }
            const auto index = compiler.addMesh(std::move(mesh), false, false);
            compiler.addObject("flow_tubes", index, inkMat, frame(triptych ? 2.25f : 0.0f), false);
        }
    }

    pbr::Atmosphere atmosphere{};
    atmosphere.horizonTint = {0.41f, 0.43f, 0.44f};
    atmosphere.zenithTint = {0.30f, 0.32f, 0.35f};
    atmosphere.groundTint = {0.22f, 0.21f, 0.20f};
    atmosphere.worldRadiance = 0.72f;
    compiler.setAtmosphere(atmosphere);
    pbr::LightDescriptor light{};
    light.kind = pbr::LightKind::Directional;
    light.positionOrDirection = -plan.layout.lightRig.keyDirection;
    light.color = plan.layout.lightRig.keyColor;
    light.radiance = 0.8f;
    light.isStatic = true;
    light.label = "pattern_study_key";
    compiler.addPunctualLight(light);
    auto world = compiler.finalize(nullptr);
    for (const auto& material : world.scene.materials) {
        if (material.unlit || material.alphaMode != scene::AlphaMode::Opaque || material.metallicFactor != 0.0f)
            throw GenerationAdmissionError(AdmissionFailure::MaterialBudget, "flow study requires opaque dielectric materials");
    }
    if (texture) {
        const auto& material = world.scene.materials[static_cast<std::size_t>(textureMat)];
        if (material.baseColor == scene::kNoTexture || material.normal == scene::kNoTexture ||
            material.metallicRoughness == scene::kNoTexture || material.occlusion == scene::kNoTexture)
            throw GenerationAdmissionError(AdmissionFailure::MaterialBudget, "flow study texture maps were not retained");
    }
    DomainRealization realized{};
    realized.patternTileResolution = texture ? bake.width : 0u;
    world.realization = realized;
    world.scene.metadata["proc2B.pattern_study"] = "flow-realizations";
    world.scene.metadata["proc2B.flow_motif_sha256"] = motif;
    world.scene.metadata["proc2B.flow_provenance_node_edge_ranges"] = provenance;
    world.scene.metadata["proc2B.pattern_samples"] = std::to_string(nodes);
    world.scene.metadata["proc2B.flow_generator_work"] = std::to_string(prepared.stats.workUnits);
    world.scene.metadata["proc2B.flow_bake_work"] = std::to_string(bakeWork);
    world.scene.metadata["proc2B.flow_bake_working_bytes"] = std::to_string(bakeBytes);
    world.scene.metadata["proc2B.flow_reserved_payload_bytes"] = std::to_string(studyEnvelope);
    world.scene.metadata["proc2B.flow_material_class"] = "opaque-core-pbr-dielectric";
    world.scene.metadata["proc2B.flow_tube_centerline"] = polylineTube ? "polyline-v1"
        : tube ? "catmull-rom-v1" : "not selected";
    world.scene.metadata["proc2B.flow_attachment"] = "local XY meters; +X/+Y UV; front +Z; upload orientation unverified";
    world.scene.metadata["proc2B.flow_relief_coverage"] = relief ? "graph edges and cap counts checked; silhouette unverified" : "not selected";
    if (alignment) {
        const auto metric = [](double value) {
            std::ostringstream out;
            out << std::setprecision(9) << value;
            return out.str();
        };
        const auto observed = std::max(alignment->sourceToTubeObserved, alignment->tubeToSourceObserved);
        world.scene.metadata["proc2B.flow_alignment"] = alignment->upperBound <= 0.002
            ? "centerline bound within 0.002 m; texture and silhouette unverified"
            : observed > 0.002 ? "centerline exceeds 0.002 m; texture and silhouette unverified"
            : "centerline 0.002 m bound unresolved; texture and silhouette unverified";
        world.scene.metadata["proc2B.flow_source_to_tube_observed_m"] = metric(alignment->sourceToTubeObserved);
        world.scene.metadata["proc2B.flow_tube_to_source_observed_m"] = metric(alignment->tubeToSourceObserved);
        world.scene.metadata["proc2B.flow_centerline_upper_bound_m"] = metric(alignment->upperBound);
        world.scene.metadata["proc2B.flow_centerline_uncertainty_m"] = metric(std::max(0.0, alignment->upperBound - observed));
        world.scene.metadata["proc2B.flow_endpoint_error_m"] = metric(alignment->endpointError);
        world.scene.metadata["proc2B.flow_ring_reconstruction_error_m"] = metric(alignment->ringReconstructionError);
        world.scene.metadata["proc2B.flow_tube_end_cap_extension_m"] = metric(alignment->capExtension);
    } else {
        world.scene.metadata["proc2B.flow_alignment"] = "tube not selected; centerline and texture alignment unverified";
    }
    return world;
}

} // namespace

CompiledWorld synthesizePatternStudy(const WorldPlan& plan, core::TaskGraph* leafWorkers,
                                     surfaces::SurfaceBakeCache* cache) {
    switch (plan.intent.preset) {
    case WorldPreset::StillCircle: return ensoStudy(plan, leafWorkers, cache);
    case WorldPreset::ResonantSand: return sandStudy(plan, leafWorkers, cache);
    case WorldPreset::LotusResonance: return lotusStudy(plan, leafWorkers, cache);
    case WorldPreset::QuietLattice: return latticeStudy(plan, leafWorkers, cache);
    case WorldPreset::Harmonograph: return harmonographStudy(plan, leafWorkers, cache);
    case WorldPreset::RiverOfOneField: return riverStudy(plan, leafWorkers, cache);
    case WorldPreset::MineralMemory: return mineralStudy(plan, leafWorkers, cache);
    case WorldPreset::FlowRealizations: return flowRealizationStudy(plan, leafWorkers, cache);
    case WorldPreset::GyroidRosetteRelief: return gyroidRosetteStudy(plan, leafWorkers, cache);
    case WorldPreset::Zen: case WorldPreset::BioCyber: case WorldPreset::Hangar: case WorldPreset::Forest:
    case WorldPreset::ContemplativeSanctuary: case WorldPreset::MineralRiverSanctuary:
    case WorldPreset::ArchiveOrbitalNight: case WorldPreset::ArchiveCyanGrid:
    case WorldPreset::ArchiveAmberCircuit: case WorldPreset::ArchiveMistGrove:
    case WorldPreset::ArchiveDeepGrove: case WorldPreset::ArchiveLeafGrove:
    case WorldPreset::FlowSanctuary: case WorldPreset::FlowBridge:
        break;
    }
    throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "unknown pattern study");
}

} // namespace mgfx::procedural2B::worlds
