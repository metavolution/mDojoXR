#include "mgfx/procedural2B/worlds/CompositionPipeline.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/procedural2B/Proc2BConfig.h"
#include "mgfx/procedural2B/environment/StarfieldNebula2B.h"
#include "mgfx/procedural2B/environment/EcologicalFieldSet.h"
#include "mgfx/procedural2B/geometry/InstancingPacker.h"
#include "mgfx/procedural2B/geometry/ReliefExtruder.h"
#include "mgfx/procedural2B/patterns/CircuitRouter.h"
#include "mgfx/procedural2B/patterns/EnsoStroke.h"
#include "mgfx/procedural2B/patterns/FlowLines.h"
#include "mgfx/procedural2B/patterns/HoneycombVoronoi.h"
#include "mgfx/procedural2B/patterns/MyceliumNetwork.h"
#include "mgfx/procedural2B/patterns/PathGraphBridge.h"
#include "mgfx/procedural2B/patterns/PolarRosette.h"
#include "mgfx/procedural2B/patterns/StrataContours.h"
#include "mgfx/procedural2B/patterns/WaveInterference.h"
#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
#include "mgfx/procedural2B/geometry/TubeSweeper.h"
#include "mgfx/procedural2B/patterns/PhyllotaxisLSystem.h"
#include "mgfx/procedural2B/patterns/SpaceColonization.h"
#endif
#include "mgfx/procedural2B/patterns/ZenSandField.h"
#include "mgfx/procedural2B/surfaces/PatternSurfaceAdapter.h"
#include "mgfx/procedural2B/surfaces/PatternTextureBaker.h"
#include "mgfx/procedural2B/surfaces/SurfaceBakeCache.h"
#include "BioCyberConduitBranches.h"
#include "PreparedFlowMotif.h"
#include "FlowStudyDiagnostics.h"

namespace mgfx::procedural2B::worlds {
namespace {

// Divide first to avoid overflow for host-supplied limits.
std::size_t share(std::size_t value, std::uint32_t percent) {
    return (value / 100u) * percent + ((value % 100u) * percent) / 100u;
}

struct DomainLimits {
    ResolvedProc2BBudget budget;
    CompilerAdmissionPolicy compiler;
};

DomainLimits domainLimits(const WorldPlan& plan, const DomainDescriptor& domain) {
    if (!domain.allowancePercent || domain.allowancePercent > 100u)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid domain allowance");
    DomainLimits out{plan.policy.budget, plan.policy.compiler};
    const auto pct = domain.allowancePercent;
    out.budget.maxTriangles = static_cast<std::uint32_t>(share(out.budget.maxTriangles, pct));
    out.budget.maxDrawBatches = static_cast<std::uint32_t>(share(out.budget.maxDrawBatches, pct));
    out.budget.maxTextureBytes = share(out.budget.maxTextureBytes, pct);
    out.compiler.maxUniqueTriangles = share(out.compiler.maxUniqueTriangles, pct);
    out.compiler.maxVertices = share(out.compiler.maxVertices, pct);
    out.compiler.maxGeometryBytes = share(out.compiler.maxGeometryBytes, pct);
    out.compiler.maxInstances = share(out.compiler.maxInstances, pct);
    out.compiler.maxObjects = share(out.compiler.maxObjects, pct);
    out.compiler.maxMaterials = share(out.compiler.maxMaterials, pct);
    out.compiler.strict = true;
    return out;
}

DomainRealization initialRealization(const WorldPlan& plan) {
    DomainRealization out{};
    switch (plan.policy.budget.tier) {
        case PerformanceTier::Low:
            out.secondaryRadialSegments = 4u;
            out.maxChordError = 0.04f;
            out.secondaryLeafFraction = 0.60f;
            break;
        case PerformanceTier::Med:
            out.secondaryRadialSegments = 6u;
            out.maxChordError = 0.025f;
            out.secondaryLeafFraction = 0.80f;
            break;
        case PerformanceTier::High:
            out.secondaryRadialSegments = 8u;
            out.maxChordError = 0.015f;
            out.secondaryLeafFraction = 1.0f;
            break;
    }
    out.patternTileResolution = std::min(plan.policy.budget.baseTileResolution, 512u);
    out.microdetailEnabled = true;
    return out;
}

#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
bool retainSecondaryOrgan(const SeedTree& seed, std::uint32_t index, float fraction) {
    // Keep one organ per attachment so a sparse profile cannot make a
    // required prototype disappear. Other organs use fixed semantic ranks.
    return index == 0u || seed.densityRank(index) < fraction;
}
#endif

scene::MaterialIndex material(SceneCompiler& compiler, const std::string& name,
                              const math::vec3& color, SemanticMaterialRole role,
                              float roughness = 0.72f) {
    SemanticMaterialSpec spec{};
    spec.name = name;
    spec.role = role;
    spec.baseColorFactor = {color.x, color.y, color.z, 1.0f};
    spec.roughnessFactor = roughness;
    return compiler.addSemanticMaterial(spec);
}

void appendBox(scene::MeshData& batch, const math::vec3& center, const math::vec3& half) {
    auto box = geometry::buildArchitecturalBox("box", half, center, 1.0f);
    // Each box face receives one complete clamp-to-edge motif, regardless of
    // its physical dimensions. This also avoids implied periodic seams.
    for (std::size_t face = 0; face < 6u; ++face) {
        const auto base = face * 4u;
        const float u = box.vertices[base + 2u].uv.x;
        const float v = box.vertices[base + 2u].uv.y;
        for (std::size_t corner = 0; corner < 4u; ++corner) {
            box.vertices[base + corner].uv.x /= u;
            box.vertices[base + corner].uv.y /= v;
        }
    }
    geometry::appendMeshTransformed(batch, box);
}

// Box UVs from the geometry owner are metres. Timber runs along V; rotate
// each face whose U edge is longer so posts and rails follow their long axis.
void orientMetricTimber(scene::MeshData& box) {
    for (std::size_t base = 0; base + 3u < box.vertices.size(); base += 4u) {
        const float u = box.vertices[base + 1u].uv.x - box.vertices[base].uv.x;
        const float v = box.vertices[base + 3u].uv.y - box.vertices[base].uv.y;
        if (u <= v) continue;
        for (std::size_t i = base; i < base + 4u; ++i) {
            auto& vertex = box.vertices[i];
            std::swap(vertex.uv.x, vertex.uv.y);
            const math::vec3 oldTangent(vertex.tangent);
            const math::vec3 tangent = glm::cross(vertex.normal, oldTangent) * vertex.tangent.w;
            vertex.tangent = math::vec4(tangent, -vertex.tangent.w);
        }
    }
}

void appendMetricBox(scene::MeshData& batch, const math::vec3& center,
                     const math::vec3& half, bool timber) {
    auto box = geometry::buildArchitecturalBox("metric_box", half, center, 1.0f);
    if (timber) orientMetricTimber(box);
    geometry::appendMeshTransformed(batch, box);
}

// Two small repeating one-metre tiles. Both are periodic in U and V, so
// repeat filtering and the baker's complete mip chain share the same seam.
scene::MaterialIndex flowSurfaceMaterial(SceneCompiler& compiler, const WorldPlan& plan,
                                         bool timber, core::TaskGraph* workers,
                                         surfaces::SurfaceBakeCache* cache, bool darkFrame = false) {
    surfaces::TextureBakeParams bake{};
    bake.width = bake.height = compiler.budget().tier == PerformanceTier::Low ? 64u : 128u;
    bake.dimensionPolicy = surfaces::TextureDimensionPolicy::RequirePowerOfTwo;
    bake.samplesPerAxis = 2u;
    bake.normalHeightScale = 0.4f;
    bake.bakeNormalAndOrm = timber || !compiler.budget().selectiveUnlitArchitecture;
    bake.seamlessWrap = true;
    bake.maxWorkingBytes = 8ull * 1024u * 1024u;
    surfaces::SurfaceBakeKeyBuilder keyBuilder;
    keyBuilder.text("flow-sanctuary-metric-surface-v2/texture-baker-v1");
    keyBuilder.boolean(timber);
    keyBuilder.u32(bake.width);
    keyBuilder.boolean(bake.bakeNormalAndOrm);
    keyBuilder.u32(static_cast<std::uint32_t>(bake.compression));
    auto key = cache ? std::move(keyBuilder).finish() : std::nullopt;
    auto cached = key ? cache->find(*key) : std::nullopt;
    surfaces::BakedTextureSet baked{};
    if (cached) baked = std::move(*cached);
    else {
        const auto evaluate = [timber](const math::vec2& uv) {
            constexpr float tau = 6.28318530718f;
            surfaces::SurfaceTexelSample s{};
            if (timber) {
                // A metre tile, with long V fibers and 18 growth lines per metre.
                const float warp = 0.22f * std::sin(tau * (uv.y * 2.0f + uv.x));
                const float ring = std::sin(tau * (18.0f * uv.x + warp));
                const float fiber = std::sin(tau * (23.0f * uv.x + 3.0f * uv.y));
                const float tone = 0.79f + 0.025f * ring + 0.010f * fiber;
                s.linearAlbedo = math::vec3(tone, tone * 0.98f, tone * 0.95f);
                s.height = 0.000075f * ring + 0.000020f * fiber;
                s.roughness = 0.68f + 0.04f * ring;
                s.ao = 0.97f;
            } else {
                const float mottling = std::sin(tau * (3.0f * uv.x + 2.0f * uv.y)) *
                                       std::sin(tau * (5.0f * uv.x - 4.0f * uv.y));
                const float tone = 0.94f + 0.035f * mottling;
                s.linearAlbedo = math::vec3(tone, tone * 0.99f, tone * 0.97f);
                s.height = 0.00012f * mottling;
                s.roughness = 0.91f;
                s.ao = 0.98f;
            }
            return s;
        };
        baked = surfaces::bakeProceduralTextureSet(evaluate, bake, workers);
        if (key) cache->insert(std::move(*key), baked);
    }
    const auto tex = surfaces::registerBakedTextures(compiler,
        timber ? "procedural2B://flow-sanctuary/timber-v2" : "procedural2B://flow-sanctuary/plaster-v1",
        baked, true);
    SemanticMaterialSpec spec{};
    spec.name = timber ? (darkFrame ? "flow_sanctuary_frame_timber" : "flow_sanctuary_deck_timber") : "flow_sanctuary_plaster";
    spec.role = timber ? SemanticMaterialRole::PrimaryDielectric : SemanticMaterialRole::ArchitecturalBackdrop;
    const auto tint = timber ? (darkFrame ? plan.layout.form.timberDark : plan.layout.form.timberPrimary) :
        math::vec3(0.76f, 0.72f, 0.64f);
    spec.baseColorFactor = {tint.x, tint.y, tint.z, 1.0f};
    spec.roughnessFactor = 1.0f;
    spec.baseColorTex = tex.baseColorTex;
    spec.normalTex = tex.normalTex;
    spec.metallicRoughnessTex = tex.ormTex;
    spec.occlusionTex = tex.ormTex;
    return compiler.addSemanticMaterial(spec);
}

scene::MeshIndex finishMesh(SceneCompiler& compiler, scene::MeshData mesh,
                            const surfaces::SculpturalLightRig& rig,
                            SemanticMaterialRole role = SemanticMaterialRole::PrimaryDielectric) {
    surfaces::bakeSculpturalVertexLighting(mesh, rig, compiler.budget().tier, role);
    return compiler.addMesh(std::move(mesh), false, false);
}

scene::MeshIndex finishPrototype(SceneCompiler& compiler, scene::MeshData mesh) {
    // Shared instances may be translated, rotated and scaled. Keep authored
    // base tint and let the material/instance supply illumination; evaluating
    // floor AO or emitter bounce at the prototype origin would be false.
    return compiler.addMesh(std::move(mesh), false, false);
}

struct PanelMaterial {
    scene::MaterialIndex material = scene::kInvalidIndex;
    LivingPhaseChannel channel{};
    bool breathing = false;
};

// This process-local recipe key is deliberately not a persisted content ID.
// Include every input read by the evaluators/generators and every texture
// semantic; change these algorithm tags when their implementations change.
std::optional<std::vector<std::uint8_t>> panelBakeKey(
    const WorldPlan& plan, unsigned motif, const SeedTree& seed,
    const surfaces::TextureBakeParams& bake,
    const patterns::HoneycombVoronoiParams& cellular,
    const patterns::CircuitRouterParams& circuit,
    const patterns::MyceliumNetworkParams& mycelium) {
    surfaces::SurfaceBakeKeyBuilder key;
    const auto v2 = [&](const math::vec2& v) { key.scalar(v.x); key.scalar(v.y); };
    const auto v3 = [&](const math::vec3& v) { key.scalar(v.x); key.scalar(v.y); key.scalar(v.z); };
    key.text("proc2b.panel-bake.process-key.v1");
    key.text("panel-evaluator-v1/cellular-v1/circuit-v1/mycelium-v1/texture-baker-v1/graph-contract-v1");
    key.text(plan.policy.compiler.generatorVersion);
    key.text(plan.policy.compiler.buildFingerprint);
    key.text(plan.policy.compiler.numericPolicy);
    key.u64(plan.intent.seed); key.u64(seed.key()); key.u32(motif);
    key.u32(static_cast<std::uint32_t>(plan.policy.budget.tier));
    key.boolean(plan.policy.budget.selectiveUnlitArchitecture);
    key.scalar(plan.intent.circuitry); key.scalar(plan.intent.symmetry);
    key.boolean(plan.intent.botany > 0.0f);
    const auto& form = plan.layout.form;
    v3(form.timberPrimary); v3(form.timberDark); v3(form.emissivePrimary); v3(form.emissiveSecondary);
    key.u32(bake.width); key.u32(bake.height); key.scalar(bake.normalHeightScale);
    key.scalar(bake.toksvigStrength); key.boolean(bake.seamlessWrap);
    key.boolean(bake.bakeNormalAndOrm); key.boolean(bake.bakeBaseColor);
    key.boolean(bake.bakeNormal); key.boolean(bake.bakeOrm);
    key.boolean(bake.retainEmissiveInBaseColorAlpha);
    key.u32(static_cast<std::uint32_t>(bake.compression));
    key.u32(static_cast<std::uint32_t>(bake.dimensionPolicy)); key.u32(bake.samplesPerAxis);
    key.u64(bake.maxWorkingBytes);
    key.text("rgba8-srgb-rgb-linear-emissive-alpha/rgba8-linear-normal/rgba8-linear-orm");
    key.text("uv-to-normalized-minus-one-plus-one/clamped-one-panel-v1");
    if (motif == 0u) {
        key.boolean(cellular.strictGraphContract);
        key.u32(static_cast<std::uint32_t>(cellular.graphUnits));
        key.u32(static_cast<std::uint32_t>(cellular.mode));
        v2(cellular.domainMin); v2(cellular.domainMax); key.boolean(cellular.embedOnXZPlane);
        key.scalar(cellular.planeCoord); key.scalar(cellular.hexRadius); key.scalar(cellular.ribHalfWidth);
        key.u32(cellular.voronoiSiteCount); key.u32(cellular.lloydRelaxationSteps); key.scalar(cellular.activeFraction);
    } else if (motif == 1u) {
        key.boolean(circuit.strictGraphContract);
        key.u32(static_cast<std::uint32_t>(circuit.graphUnits));
        v2(circuit.domainMin); v2(circuit.domainMax); key.boolean(circuit.embedOnXZPlane);
        key.scalar(circuit.planeCoord); key.u32(static_cast<std::uint32_t>(circuit.symmetry));
        key.u32(circuit.busBundleCount); key.u32(circuit.lanesPerBundle); key.scalar(circuit.activeFraction);
        key.scalar(circuit.gridPitch); key.scalar(circuit.traceRadius); key.scalar(circuit.laneSpacing);
        key.scalar(circuit.chamferLength); key.scalar(circuit.viaOuterRadius); key.scalar(circuit.viaInnerRadius);
        key.boolean(circuit.includeCentralCoreRing);
    } else {
        v2(mycelium.domainMin); v2(mycelium.domainMax); key.boolean(mycelium.embedOnXZPlane);
        key.scalar(mycelium.planeCoord); key.u32(mycelium.sporeRootCount); key.u32(mycelium.initialTipsPerSpore);
        key.u32(mycelium.nutrientHotspotCount); key.scalar(mycelium.activeFraction); key.scalar(mycelium.stepLength);
        key.u32(mycelium.maxSteps); key.u32(mycelium.maxNodes); key.scalar(mycelium.branchProbability);
        key.scalar(mycelium.branchHalfAngleRadians); key.scalar(mycelium.chemotaxisWeight);
        key.scalar(mycelium.curlMeanderWeight); key.scalar(mycelium.curlFrequency);
        key.scalar(mycelium.anastomosisRadius); key.u32(mycelium.minTopologicalSeparationForFusion);
        key.scalar(mycelium.tipRadius); key.scalar(mycelium.murrayExponent); key.scalar(mycelium.maxRootRadius);
        key.boolean(mycelium.strictForestTopology);
        key.u32(static_cast<std::uint32_t>(mycelium.graphUnits));
    }
    return std::move(key).finish();
}

// The surface and relief use exactly the same seeded paths. Keep their
// parameters together so changes cannot silently misalign the two layers.
patterns::EnsoStrokeParams contemplativeEnsoPanelParams() {
    patterns::EnsoStrokeParams p{};
    p.radius = 0.68f;
    p.halfWidth = 0.052f;
    return p;
}

patterns::StrataContoursParams mineralPanelParams() {
    patterns::StrataContoursParams p{};
    p.gridX = p.gridY = 28u;
    p.levelCount = 4u;
    p.halfWidth = 0.014f;
    return p;
}

patterns::FlowLinesParams riverPanelParams() {
    patterns::FlowLinesParams p{};
    p.seedColumns = p.seedRows = 3u;
    p.maxStepsPerLine = 32u;
    p.stepLength = 0.045f;
    p.minSeparation = 0.10f;
    p.halfWidth = 0.015f;
    p.driftVelocity = {0.55f, 0.08f};
    return p;
}

AdmissionFailure patternFailure(const patterns::PatternGenerationError& error) {
    // Work/output failures are terminal here: a work failure can come from
    // either path generation or the bake, and the error does not identify which.
    return error.reason == patterns::PatternGenerationFailure::ScratchLimit
        ? AdmissionFailure::ScratchBudget : AdmissionFailure::InvalidInput;
}

PanelMaterial panelMaterial(SceneCompiler& compiler, const WorldPlan& plan,
                            unsigned motif, core::TaskGraph* workers, surfaces::SurfaceBakeCache* cache,
                            const DomainRealization& realization) {
    const auto& form = plan.layout.form;
    const SeedTree seed = SeedTree(plan.intent.seed).indexed("panel-motif", motif);
    if (plan.intent.preset == WorldPreset::MineralRiverSanctuary) {
        surfaces::TextureBakeParams bake{};
        const auto resolution = std::min(compiler.budget().baseTileResolution, realization.patternTileResolution);
        if (resolution < 128u)
            throw GenerationAdmissionError(AdmissionFailure::TextureBudget,
                "mineral river sanctuary panels require a tile resolution of at least 128");
        bake.width = bake.height = resolution;
        bake.dimensionPolicy = surfaces::TextureDimensionPolicy::RequirePowerOfTwo;
        bake.samplesPerAxis = compiler.budget().tier == PerformanceTier::High ? 2u : 1u;
        bake.bakeNormalAndOrm = !compiler.budget().selectiveUnlitArchitecture;
        bake.seamlessWrap = false;
        bake.maxWorkingBytes = compiler.budget().tier == PerformanceTier::Low ? 32ull * 1024u * 1024u :
                               compiler.budget().tier == PerformanceTier::Med ? 64ull * 1024u * 1024u :
                               128ull * 1024u * 1024u;
        patterns::PatternGenerationLimits limits{};
        limits.maxPathSamples = 16'384u;
        limits.maxWorkUnits = 32'000'000u;
        limits.maxWorkingBytes = bake.maxWorkingBytes;
        surfaces::PatternSurfaceStyle style{};
        style.backgroundLinear = motif == 0u ? form.stonePrimary : form.timberDark;
        style.strokeLinear = motif == 0u ? form.sandTint * 0.72f : form.emissivePrimary * 0.70f;
        style.backgroundRoughness = 0.86f;
        style.strokeRoughness = 0.62f;
        style.strokeHeight = 0.0014f;
        style.edgeSoftness = 0.008f;
        const surfaces::FieldBandStyle noUnderlay{};
        const auto baked = motif == 0u
            ? surfaces::bakeStrataSurface(mineralPanelParams(), seed, style, std::nullopt, noUnderlay, bake, limits, workers, cache)
            : surfaces::bakeFlowSurface(riverPanelParams(), seed, style, std::nullopt, noUnderlay, bake, limits, workers, cache);
        if (!baked)
            throw GenerationAdmissionError(patternFailure(baked.error()),
                "mineral river sanctuary panel bake failed: " + baked.error().message);
        const auto textures = surfaces::registerBakedTextures(compiler,
            "procedural2B://successor/" + std::to_string(plan.intent.seed) + "/mineral_river_panel_" + std::to_string(motif),
            baked->textures, false);
        SemanticMaterialSpec spec{};
        spec.name = "mineral_river_panel_motif_" + std::to_string(motif);
        spec.role = SemanticMaterialRole::ArchitecturalBackdrop;
        spec.baseColorTex = textures.baseColorTex;
        spec.normalTex = textures.normalTex;
        spec.metallicRoughnessTex = textures.ormTex;
        spec.occlusionTex = textures.ormTex;
        PanelMaterial out{};
        out.material = compiler.addSemanticMaterial(spec);
        return out;
    }
    if (plan.intent.preset == WorldPreset::ContemplativeSanctuary) {
        surfaces::TextureBakeParams bake{};
        const auto resolution = std::min(compiler.budget().baseTileResolution, realization.patternTileResolution);
        if (resolution < 128u)
            throw GenerationAdmissionError(AdmissionFailure::TextureBudget,
                "contemplative sanctuary panels require a tile resolution of at least 128");
        bake.width = bake.height = resolution;
        bake.dimensionPolicy = surfaces::TextureDimensionPolicy::RequirePowerOfTwo;
        bake.samplesPerAxis = compiler.budget().tier == PerformanceTier::High ? 2u : 1u;
        bake.bakeNormalAndOrm = !compiler.budget().selectiveUnlitArchitecture;
        bake.seamlessWrap = false;
        bake.maxWorkingBytes = compiler.budget().tier == PerformanceTier::Low ? 32ull * 1024u * 1024u :
                               compiler.budget().tier == PerformanceTier::Med ? 64ull * 1024u * 1024u :
                               128ull * 1024u * 1024u;
        patterns::PatternGenerationLimits limits{};
        limits.maxPathSamples = 16'384u;
        limits.maxWorkUnits = 32'000'000u;
        limits.maxWorkingBytes = bake.maxWorkingBytes;

        surfaces::PatternSurfaceStyle style{};
        style.backgroundLinear = glm::mix(form.sandTint, form.timberPrimary, 0.25f);
        style.backgroundRoughness = 0.84f;
        style.strokeLinear = form.timberDark;
        style.strokeRoughness = 0.42f;
        style.strokeHeight = 0.0014f;
        style.edgeSoftness = 0.008f;

        std::expected<surfaces::PatternSurfaceBake, patterns::PatternGenerationError> bakedResult =
            std::unexpected(patterns::PatternGenerationError{patterns::PatternGenerationFailure::InvalidInput, "uninitialized"});
        if (motif == 0u) {
            bakedResult = surfaces::bakeEnsoSurface(contemplativeEnsoPanelParams(), seed, style, bake, limits, workers, cache);
        } else if (motif == 1u) {
            patterns::PolarRosetteParams rosette{};
            patterns::WaveInterferenceParams underlay{};
            underlay.preset = patterns::WavePreset::Quasicrystal;
            underlay.quasiDirections = 4u;
            underlay.quasiCycles = 6.0f;
            surfaces::FieldBandStyle faint{};
            faint.bandLinear = glm::mix(style.backgroundLinear, form.emissiveSecondary, 0.22f);
            faint.bandRoughness = 0.80f;
            faint.bandHeight = 0.0005f;
            faint.halfWidth = 0.012f;
            faint.edgeSoftness = 0.006f;
            faint.opacity = 0.35f;
            bakedResult = surfaces::bakeRosetteSurface(rosette, seed, style, underlay, faint, bake, limits, workers, cache);
        } else {
            patterns::FlowLinesParams flow{};
            patterns::WaveInterferenceParams underlay{};
            underlay.preset = patterns::WavePreset::LatticeRipple;
            underlay.maxMode = 3u;
            underlay.rippleTerms = 4u;
            surfaces::FieldBandStyle ripple{};
            ripple.bandLinear = glm::mix(style.backgroundLinear, form.sandTint, 0.30f);
            ripple.bandRoughness = 0.78f;
            ripple.bandHeight = 0.0005f;
            ripple.halfWidth = 0.014f;
            ripple.edgeSoftness = 0.006f;
            ripple.opacity = 0.30f;
            bakedResult = surfaces::bakeFlowSurface(flow, seed, style, underlay, ripple, bake, limits, workers, cache);
        }
        if (!bakedResult) {
            throw GenerationAdmissionError(patternFailure(bakedResult.error()),
                "contemplative sanctuary panel bake failed: " + bakedResult.error().message);
        }
        const auto textures = surfaces::registerBakedTextures(
            compiler,
            "procedural2B://successor/" + std::to_string(plan.intent.seed) + "/sanctuary_panel_" + std::to_string(motif),
            bakedResult->textures, false);
        SemanticMaterialSpec spec{};
        spec.name = "sanctuary_panel_motif_" + std::to_string(motif);
        spec.role = SemanticMaterialRole::ArchitecturalBackdrop;
        spec.baseColorTex = textures.baseColorTex;
        spec.normalTex = textures.normalTex;
        spec.metallicRoughnessTex = textures.ormTex;
        spec.occlusionTex = textures.ormTex;
        PanelMaterial out{};
        out.material = compiler.addSemanticMaterial(spec);
        return out;
    }
    patterns::HoneycombVoronoiParams cellularParams{};
    cellularParams.mode = patterns::CellularPatternMode::KumikoAsanoha;
    cellularParams.strictGraphContract = true;
    cellularParams.graphUnits = math2B::PatternGraphUnits::NormalizedSurface;
    cellularParams.hexRadius = 0.23f;
    cellularParams.ribHalfWidth = 0.015f;
    patterns::CircuitRouterParams circuitParams{};
    circuitParams.strictGraphContract = true;
    circuitParams.graphUnits = math2B::PatternGraphUnits::NormalizedSurface;
    circuitParams.symmetry = patterns::CircuitSymmetryMode::QuadrantD2;
    circuitParams.busBundleCount = 3u;
    circuitParams.lanesPerBundle = 2u;
    patterns::MyceliumNetworkParams myceliumParams{};
    myceliumParams.sporeRootCount = 3u;
    myceliumParams.initialTipsPerSpore = 3u;
    myceliumParams.maxSteps = 30u;
    myceliumParams.maxNodes = 220u;
    myceliumParams.strictForestTopology = true;
    myceliumParams.graphUnits = math2B::PatternGraphUnits::NormalizedSurface;
    surfaces::TextureBakeParams bake{};
    bake.width = bake.height = std::min(compiler.budget().baseTileResolution, realization.patternTileResolution);
    bake.dimensionPolicy = surfaces::TextureDimensionPolicy::RequirePowerOfTwo;
    bake.samplesPerAxis = 2u;
    bake.bakeNormalAndOrm = !compiler.budget().selectiveUnlitArchitecture;
    bake.seamlessWrap = false;
    bake.maxWorkingBytes = compiler.budget().tier == PerformanceTier::Low ? 32ull * 1024u * 1024u :
                           compiler.budget().tier == PerformanceTier::Med ? 64ull * 1024u * 1024u :
                           128ull * 1024u * 1024u;
    auto key = cache ? panelBakeKey(plan, motif, seed, bake, cellularParams, circuitParams, myceliumParams)
                     : std::nullopt;
    auto cached = key ? cache->find(*key) : std::nullopt;
    surfaces::BakedTextureSet baked{};
    if (cached) {
        baked = std::move(*cached);
    } else {
        patterns::CellularPatternField cellular{};
        math2B::PatternGraph graph{};
        if (motif == 0u) cellular = patterns::generateHoneycombVoronoi(cellularParams, seed);
        else if (motif == 1u && plan.intent.circuitry > 0.0f)
            graph = patterns::generateCircuitPattern(circuitParams, seed);
#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
        else if (motif == 2u && plan.intent.botany > 0.0f)
            graph = patterns::generateMyceliumNetwork(myceliumParams, seed);
#endif
        // The fields are immutable; the baker drains stripe tasks before return.
        const auto evaluate = [&](const math::vec2& uv) {
            surfaces::SurfaceTexelSample sample{};
            math::vec2 point = uv * 2.0f - math::vec2(1.0f);
            // Reducing symmetry smoothly shears the symmetric circuit motif;
            // topology stays fixed while the directional bias increases.
            if (motif == 1u) point.x += (1.0f - plan.intent.symmetry) * 0.15f * point.y;
            float line = 0.0f;
            if (motif == 0u) {
                const auto q = cellular.evaluateSdf2D(point);
                line = std::clamp(0.5f - q.ribSignedDistance / 0.012f, 0.0f, 1.0f);
                const auto paper = glm::mix(math::vec3(0.75f, 0.68f, 0.55f),
                                            form.emissiveSecondary * 0.8f, 0.18f);
                sample.linearAlbedo = glm::mix(paper * (0.9f + 0.1f * q.cellRandom01), form.timberDark, line);
            } else {
                if (!graph.edges.empty()) {
                    const auto q = graph.querySdf2D(point);
                    line = std::clamp(0.5f - q.signedDistance / 0.012f, 0.0f, 1.0f);
                }
                const float grain = 0.5f + 0.5f * std::sin(uv.x * 80.0f + std::sin(uv.y * 14.0f));
                sample.linearAlbedo = glm::mix(form.timberDark, form.timberPrimary, grain * 0.65f);
                sample.linearAlbedo = glm::mix(sample.linearAlbedo, form.emissivePrimary * 0.7f, line * 0.65f);
                sample.emissiveMask = line * std::clamp(plan.intent.circuitry, 0.0f, 1.0f) * 0.7f;
            }
            sample.height = -0.004f * line;
            sample.roughness = 0.70f;
            sample.ao = 0.95f - 0.20f * line;
            return sample;
        };
        baked = surfaces::bakeProceduralTextureSet(evaluate, bake, workers);
        if (key) cache->insert(std::move(*key), baked);
    }
    const auto textures = surfaces::registerBakedTextures(
        compiler, "procedural2B://successor/" + std::to_string(plan.intent.seed) + "/panel_" + std::to_string(motif),
        baked, false);
    SemanticMaterialSpec spec{};
    spec.name = "panel_motif_" + std::to_string(motif);
    spec.role = SemanticMaterialRole::ArchitecturalBackdrop;
    spec.baseColorTex = textures.baseColorTex;
    spec.normalTex = textures.normalTex;
    spec.metallicRoughnessTex = textures.ormTex;
    spec.occlusionTex = textures.ormTex;
    PanelMaterial out{};
    // Only unlit panels have a shader that consumes the baked alpha mask.
    if (compiler.budget().selectiveUnlitArchitecture && motif == 1u &&
        plan.intent.circuitry > 0.0f && plan.intent.emissiveActivity > 0.0f) {
        spec.emissiveFactor = form.emissivePrimary;
        const float activity = plan.intent.emissiveActivity * 2.0f;
        spec.emissiveStrength = 0.65f * activity;
        out.channel.baseEmissive = form.emissivePrimary * (0.65f * activity);
        out.channel.phaseGroup = 0u;
        out.channel.pulseAmplitude = 0.24f * activity;
        out.channel.pulseFrequencyHz = 0.19f;
        out.channel.solitonSpeed = 0.0f;
        out.channel.mode = LivingAnimationMode::Breathing;
        out.breathing = true;
    }
    out.material = compiler.addSemanticMaterial(spec);
    return out;
}

// One metric source mesh is reused at two rigid wall frames. Width and depth
// stay in metres; there is no nonuniform panel-space scaling of the strokes.
void flowInserts(SceneCompiler& compiler, const WorldPlan& plan, const PreparedFlowMotif& motif) {
    compiler.checkMeshCapacity(kPreparedFlowMaxEdges * 20u, kPreparedFlowMaxEdges * 30u);
    patterns::PatternGenerationLimits limits{};
    limits.maxPathSamples = kPreparedFlowMaxSamples;
    constexpr std::uint64_t extrusionWorkReserve = 1'000'000u;
    if (motif.stats.workUnits > kPreparedFlowMaxWorkUnits - extrusionWorkReserve)
        throw GenerationAdmissionError(AdmissionFailure::ScratchBudget, "flow sanctuary work allowance exhausted");
    limits.maxWorkUnits = kPreparedFlowMaxWorkUnits - motif.stats.workUnits - extrusionWorkReserve;
    limits.maxWorkingBytes = kPreparedFlowWorkingBytes;
    patterns::PathGraphLoweringParams lowering{};
    const auto leftBay = std::find_if(plan.layout.wallBays.begin(), plan.layout.wallBays.end(),
        [](const PreparedWallBay& bay) { return bay.id == 2u; });
    if (leftBay == plan.layout.wallBays.end())
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "flow sanctuary wall frame is missing");
    lowering.graphId = leftBay->patternGraphId;
    lowering.units = math2B::PatternGraphUnits::Meters;
    lowering.buildSpatialIndex2D = false;
    const auto graph = patterns::lowerPathsToPatternGraph(motif.paths, lowering, limits);
    if (!graph || graph->nodes.size() != motif.nodeCount || graph->edges.size() != motif.edgeCount)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "flow sanctuary graph lost source topology");
    try {
        flow_study_diagnostics::verifyGraph(motif.paths, *graph);
    } catch (const std::invalid_argument& error) {
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, error.what());
    }
    geometry::GraphExtrudeParams extrusion{};
    extrusion.name = "flow_sanctuary_relief_mesh";
    extrusion.extrusionDepth = 0.012f;
    extrusion.includeViaPads = false;
    extrusion.joinMode = geometry::ReliefJoinMode::ChamferedMiter;
    extrusion.maxMiterRatio = 2.0f;
    extrusion.capOpenTerminals = true;
    auto relief = geometry::extrudePatternGraphRelief(*graph, extrusion);
    const auto quads = motif.edgeCount * 3u + motif.paths.size() * 2u;
    if (relief.vertices.size() != quads * 4u || relief.indices.size() != quads * 6u)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "flow sanctuary relief lost edges or caps");
    const auto mesh = compiler.addMesh(std::move(relief), false, false);
    const auto mat = material(compiler, "flow_sanctuary_ink", {0.045f, 0.12f, 0.14f},
                              SemanticMaterialRole::PrimaryDielectric, 0.46f);
    const bool bridge = plan.intent.preset == WorldPreset::FlowBridge;
    const std::array<unsigned, 2> bayIds = bridge ? std::array<unsigned, 2>{2u, 5u} :
                                                    std::array<unsigned, 2>{2u, 3u};
    for (const unsigned id : bayIds) {
        const auto it = std::find_if(plan.layout.wallBays.begin(), plan.layout.wallBays.end(),
            [id](const PreparedWallBay& bay) { return bay.id == id; });
        if (it == plan.layout.wallBays.end() || it->patternGraphId != lowering.graphId ||
            it->attachment.halfExtent.x < 1.1f ||
            it->attachment.halfExtent.y < 1.1f)
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "flow sanctuary wall frame is missing or too small");
        const auto& frame = it->attachment;
        math::mat4 transform(1.0f);
        transform[0] = math::vec4(frame.axisU, 0.0f);
        transform[1] = math::vec4(frame.axisV, 0.0f);
        transform[2] = math::vec4(frame.normal, 0.0f);
        // The graph's base is on the actual inner shell face; its positive
        // extrusion runs inward from that contact plane.
        transform[3] = math::vec4(frame.origin, 1.0f);
        const char* name = bridge ? (id == 2u ? "flow_bridge_left" : "flow_bridge_right") :
                                    (id == 2u ? "flow_sanctuary_left" : "flow_sanctuary_right");
        compiler.addObject(name, mesh, mat, transform, false);
    }
}

void court(SceneCompiler& compiler, const WorldPlan& plan, core::TaskGraph* workers,
           surfaces::SurfaceBakeCache* cache) {
    const auto& l = plan.layout;
    const auto& walkable = l.walkableCourt;
    if (plan.intent.preset == WorldPreset::Forest && !l.forestPath)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "forest path is not prepared");
    const auto lo = plan.intent.preset == WorldPreset::Forest ? l.forestPath->minXZ : walkable.minXZ;
    const auto hi = plan.intent.preset == WorldPreset::Forest ? l.forestPath->maxXZ : walkable.maxXZ;
    const auto center = (lo + hi) * 0.5f;
    const auto half = (hi - lo) * 0.5f;
    auto floor = geometry::buildArchitecturalBox("walkable_floor",
        {half.x, 0.06f, half.y}, {center.x, walkable.elevation - 0.06f, center.y},
        (plan.intent.preset == WorldPreset::FlowSanctuary || plan.intent.preset == WorldPreset::FlowBridge) ? 1.0f : 0.35f);
    const auto color = plan.intent.preset == WorldPreset::Hangar ? math::vec3(0.16f, 0.20f, 0.22f) :
                       plan.intent.preset == WorldPreset::Forest ? math::vec3(0.27f, 0.23f, 0.17f) : l.form.timberPrimary;
    const bool flow = plan.intent.preset == WorldPreset::FlowSanctuary ||
                      plan.intent.preset == WorldPreset::FlowBridge;
    if (flow) orientMetricTimber(floor);
    const auto mat = flow ? flowSurfaceMaterial(compiler, plan, true, workers, cache) :
        material(compiler, plan.intent.preset == WorldPreset::Forest ? "forest_walkable_path" : "court_deck",
                 color, SemanticMaterialRole::PrimaryDielectric, 0.6f);
    const auto mesh = finishMesh(compiler, std::move(floor), l.lightRig);
    compiler.addObject("court_walkable_floor", mesh, mat, math::mat4(1.0f), false);
}

void configureLighting(SceneCompiler& compiler, const WorldPlan& plan) {
    const auto& l = plan.layout;
    // One architecture-owned key and ambient environment serve all domains;
    // unlit surfaces already receive the prepared rig in their vertex colors.
    pbr::Atmosphere atmosphere{};
    atmosphere.horizonTint = l.lightRig.skyIrradiance * 0.7f;
    atmosphere.zenithTint = l.lightRig.skyIrradiance * 0.5f;
    atmosphere.groundTint = l.lightRig.groundIrradiance;
    atmosphere.worldRadiance = 0.72f;
    compiler.setAtmosphere(atmosphere);
    pbr::LightDescriptor key{};
    key.kind = pbr::LightKind::Directional;
    key.positionOrDirection = -l.lightRig.keyDirection;
    key.color = l.lightRig.keyColor;
    key.radiance = 0.8f;
    key.isStatic = true;
    key.label = "successor_skylight_key";
    compiler.addPunctualLight(key);
}

void emitConduit(SceneCompiler& compiler, const WorldPlan& plan, const DomainRealization& realization) {
    // A fixed, versioned rank keeps this single semantic candidate stable as
    // density increases and retains it in the default density-one recipe.
    constexpr float conduitRank = 0.25f;
    if (conduitRank >= std::clamp(plan.intent.density * 0.5f, 0.0f, 1.0f) ||
        plan.intent.circuitry <= 0.0f || plan.intent.emissiveActivity <= 0.0f) return;
    const auto& l = plan.layout;
    const float z = l.centerZ, d = l.hallHalfDepth, floor = l.floorY;
    constexpr std::uint32_t segments = 64u, radial = 6u;
    constexpr float tau = 6.28318530718f;
    const float back = z - d + 0.22f;
    // Sweep a closed elliptical centerline. Duplicate the final ring with the
    // exact first frame so UV 0/1 share position and orientation; no end caps.
    std::array<math::vec3, segments + 1u> centers{};
    std::array<float, segments + 1u> arc{};
    for (std::uint32_t i = 0; i <= segments; ++i) {
        const float angle = tau * static_cast<float>(i % segments) / segments;
        centers[i] = {3.2f * std::cos(angle), floor + 2.50f + 0.43f * std::sin(angle), back};
        if (i) arc[i] = arc[i - 1u] + glm::length(centers[i] - centers[i - 1u]);
    }
    compiler.checkMeshCapacity((segments + 1u) * (radial + 1u), segments * radial * 6u);
    scene::MeshData tube{};
    tube.name = "closed_arc_length_conduit";
    tube.vertices.reserve((segments + 1u) * (radial + 1u));
    tube.indices.reserve(segments * radial * 6u);
    for (std::uint32_t i = 0; i <= segments; ++i) {
        const float angle = tau * static_cast<float>(i % segments) / segments;
        const auto normal = glm::normalize(math::vec3(0.43f * std::cos(angle), 3.2f * std::sin(angle), 0.0f));
        const math::vec3 binormal{0.0f, 0.0f, -1.0f};
        for (std::uint32_t j = 0; j <= radial; ++j) {
            const float u = static_cast<float>(j) / radial;
            const float angleAround = tau * static_cast<float>(j % radial) / radial;
            const auto outward = normal * std::cos(angleAround) + binormal * std::sin(angleAround);
            const auto tangent = -normal * std::sin(angleAround) + binormal * std::cos(angleAround);
            scene::Vertex vertex{};
            vertex.position = centers[i] + outward * 0.022f;
            vertex.normal = outward;
            vertex.uv = {u, arc[i] / arc[segments]};
            vertex.color = math::vec4(1.0f);
            vertex.tangent = math::vec4(tangent, 1.0f);
            tube.vertices.push_back(vertex);
        }
    }
    for (std::uint32_t i = 0; i < segments; ++i) {
        for (std::uint32_t j = 0; j < radial; ++j) {
            const auto a = i * (radial + 1u) + j;
            const auto b = a + radial + 1u;
            tube.indices.insert(tube.indices.end(), {a, a + 1u, b + 1u, a, b + 1u, b});
        }
    }
    const auto tubeMesh = finishMesh(compiler, std::move(tube), l.lightRig, SemanticMaterialRole::LivingLuminaire);
    // Direct unlit's arc-length path exists in the textured material family.
    // A constant opaque mask selects it without borrowing the conduit UV for a
    // separate color pattern; the PBR path uses the same texture safely.
    surfaces::TextureBakeParams maskBake{};
    maskBake.width = maskBake.height = 4u;
    maskBake.dimensionPolicy = surfaces::TextureDimensionPolicy::RequirePowerOfTwo;
    maskBake.bakeNormalAndOrm = false;
    maskBake.maxWorkingBytes = 1024u * 1024u;
    const auto mask = surfaces::bakeProceduralTextureSet([](const math::vec2&) {
        surfaces::SurfaceTexelSample sample{};
        sample.linearAlbedo = math::vec3(1.0f);
        sample.emissiveMask = 1.0f;
        return sample;
    }, maskBake);
    const auto maskTexture = surfaces::registerBakedTextures(
        compiler, "procedural2B://successor/conduit-mask", mask, true);
    SemanticMaterialSpec light{};
    light.name = "conduit_emission";
    light.role = SemanticMaterialRole::LivingLuminaire;
    light.baseColorFactor = {0.08f, 0.13f, 0.12f, 1.0f};
    light.baseColorTex = maskTexture.baseColorTex;
    light.emissiveFactor = l.form.emissivePrimary;
    const float activity = plan.intent.emissiveActivity * 2.0f;
    light.emissiveStrength = 0.65f * activity;
    const auto lightMat = compiler.addSemanticMaterial(light);
    LivingPhaseChannel channel{};
    channel.phaseGroup = 1u;
    channel.baseEmissive = l.form.emissivePrimary * (0.65f * activity);
    channel.pulseAmplitude = 0.36f * activity;
    channel.pulseFrequencyHz = 0.17f;
    channel.solitonSpeed = 0.16f;
    channel.solitonWidth = 0.12f;
    channel.mode = LivingAnimationMode::ArcLengthPulse;
    compiler.addLivingObject("traveling_conduit", tubeMesh, lightMat, channel);
    if (realization.microdetailEnabled) emitBioCyberConduitBranches(compiler, plan, lightMat, channel);
}

// A single canonical relief candidate is anchored to the lowest-ranked circuit
// bay, so raising density can add it but cannot move an existing relief.
void emitPanelRelief(SceneCompiler& compiler, const WorldPlan& plan, const PreparedWallBay& bay) {
    if (plan.intent.preset == WorldPreset::MineralRiverSanctuary) {
        const SeedTree motifSeed = SeedTree(plan.intent.seed).indexed("panel-motif", bay.motif);
        patterns::PatternGenerationLimits limits{};
        limits.maxPathSamples = 16'384u;
        limits.maxWorkUnits = 32'000'000u;
        limits.maxWorkingBytes = 32ull * 1024u * 1024u;
        std::vector<math2B::SampledPath2D> paths;
        if (bay.motif == 0u) {
            auto generated = patterns::generateStrataContours(mineralPanelParams(), motifSeed.child("strata"), limits);
            if (!generated)
                throw GenerationAdmissionError(patternFailure(generated.error()), "mineral relief generation failed: " + generated.error().message);
            paths = std::move(generated->paths);
        } else {
            auto generated = patterns::generateFlowLines(riverPanelParams(), motifSeed.child("flow"), limits);
            if (!generated)
                throw GenerationAdmissionError(patternFailure(generated.error()), "river relief generation failed: " + generated.error().message);
            paths = std::move(generated->paths);
        }
        // Whole paths retain their topology and remain registered to the baked
        // panel. The fixed edge ceiling bounds both graph and extruded mesh.
        std::vector<math2B::SampledPath2D> selected;
        std::size_t edgeCount = 0u;
        for (auto& path : paths) {
            if (path.samples.size() < 2u) continue;
            const std::size_t edges = path.closed ? path.samples.size() : path.samples.size() - 1u;
            if (edges > 256u - edgeCount) continue;
            edgeCount += edges;
            selected.push_back(std::move(path));
        }
        if (selected.empty()) return;
        patterns::PathGraphLoweringParams lowering{};
        lowering.graphId = bay.patternGraphId;
        lowering.radiusScale = 0.55f;
        lowering.buildSpatialIndex2D = false;
        const auto lowered = patterns::lowerPathsToPatternGraph(selected, lowering, limits);
        if (!lowered)
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "mineral river relief lowering failed: " + lowered.error().message);
        const auto& graph = *lowered;
        if (!graph.networkContract() || graph.networkContract()->graphId != bay.patternGraphId)
            throw GenerationAdmissionError(AdmissionFailure::Identity, "mineral river relief graph does not match prepared bay");
        if (graph.edges.size() > 256u)
            throw GenerationAdmissionError(AdmissionFailure::GeometryBudget, "mineral river relief exceeds edge limit");
        compiler.checkMeshCapacity(graph.edges.size() * 20u, graph.edges.size() * 30u);
        geometry::GraphExtrudeParams extrusion{};
        extrusion.name = bay.motif == 0u ? "mineral_contour_relief" : "river_flow_relief";
        extrusion.extrusionDepth = 0.018f;
        extrusion.includeViaPads = false;
        extrusion.joinMode = geometry::ReliefJoinMode::ChamferedMiter;
        extrusion.capOpenTerminals = true;
        auto local = geometry::extrudePatternGraphRelief(graph, extrusion);
        if (local.indices.empty()) return;
        math::mat4 transform(1.0f);
        transform[0] = math::vec4(bay.attachment.axisU * bay.attachment.halfExtent.x, 0.0f);
        transform[1] = math::vec4(bay.attachment.axisV * bay.attachment.halfExtent.y, 0.0f);
        transform[2] = math::vec4(bay.attachment.normal, 0.0f);
        transform[3] = math::vec4(bay.attachment.origin + bay.attachment.normal * 0.001f, 1.0f);
        scene::MeshData world{};
        world.name = extrusion.name;
        geometry::appendMeshTransformed(world, local, transform);
        const auto color = bay.motif == 0u ? plan.layout.form.sandTint * 0.72f : plan.layout.form.emissivePrimary * 0.70f;
        const auto mat = material(compiler, extrusion.name, color, SemanticMaterialRole::PrimaryDielectric, 0.62f);
        const auto mesh = finishMesh(compiler, std::move(world), plan.layout.lightRig);
        compiler.addObject(extrusion.name, mesh, mat, math::mat4(1.0f), false);
        return;
    }
    if (plan.intent.preset == WorldPreset::ContemplativeSanctuary) {
        const SeedTree motifSeed = SeedTree(plan.intent.seed).indexed("panel-motif", bay.motif);
        patterns::PatternGenerationLimits limits{};
        limits.maxPathSamples = 16'384u;
        limits.maxWorkUnits = 32'000'000u;
        limits.maxWorkingBytes = 32ull * 1024u * 1024u;
        const auto stroke = patterns::generateEnsoStroke(contemplativeEnsoPanelParams(), motifSeed, limits);
        if (!stroke)
            throw GenerationAdmissionError(patternFailure(stroke.error()),
                "sanctuary relief generation failed: " + stroke.error().message);
        const std::array<math2B::SampledPath2D, 1> paths{{stroke->path}};
        patterns::PathGraphLoweringParams lowering{};
        lowering.graphId = bay.patternGraphId;
        lowering.units = math2B::PatternGraphUnits::NormalizedSurface;
        lowering.radiusScale = 0.45f;
        lowering.buildSpatialIndex2D = false;
        const auto lowered = patterns::lowerPathsToPatternGraph(paths, lowering, limits);
        if (!lowered)
            throw GenerationAdmissionError(patternFailure(lowered.error()),
                "sanctuary relief lowering failed: " + lowered.error().message);
        if (lowered->edges.empty()) return;
        const auto& graph = *lowered;
        if (!graph.networkContract() || graph.networkContract()->graphId != bay.patternGraphId)
            throw GenerationAdmissionError(AdmissionFailure::Identity, "sanctuary relief graph does not match prepared bay");
        if (graph.edges.size() > 256u)
            throw GenerationAdmissionError(AdmissionFailure::GeometryBudget, "sanctuary relief exceeds edge limit");
        compiler.checkMeshCapacity(graph.edges.size() * 20u, graph.edges.size() * 30u);
        geometry::GraphExtrudeParams extrusion{};
        extrusion.name = "raised_circuit_relief";
        extrusion.extrusionDepth = 0.022f;
        extrusion.includeViaPads = false;
        extrusion.joinMode = geometry::ReliefJoinMode::ChamferedMiter;
        extrusion.capOpenTerminals = true;
        auto local = geometry::extrudePatternGraphRelief(graph, extrusion);
        if (local.indices.empty()) return;
        const auto& l = plan.layout;
        math::mat4 transform(1.0f);
        transform[0] = math::vec4(bay.attachment.axisU * bay.attachment.halfExtent.x, 0.0f);
        transform[1] = math::vec4(bay.attachment.axisV * bay.attachment.halfExtent.y, 0.0f);
        transform[2] = math::vec4(bay.attachment.normal, 0.0f);
        transform[3] = math::vec4(bay.attachment.origin + bay.attachment.normal * 0.001f, 1.0f);
        scene::MeshData world{};
        world.name = extrusion.name;
        geometry::appendMeshTransformed(world, local, transform);
        const auto mat = material(compiler, "sanctuary_enso_relief", plan.layout.form.emissiveSecondary * 0.65f,
                                  SemanticMaterialRole::PrimaryDielectric, 0.36f);
        const auto mesh = finishMesh(compiler, std::move(world), l.lightRig);
        compiler.addObject("raised_circuit_relief", mesh, mat, math::mat4(1.0f), false);
        return;
    }
    patterns::CircuitRouterParams params{};
    params.strictGraphContract = true;
    params.graphUnits = math2B::PatternGraphUnits::NormalizedSurface;
    params.symmetry = patterns::CircuitSymmetryMode::QuadrantD2;
    params.busBundleCount = 3u;
    params.lanesPerBundle = 2u;
    // Same graph and UV domain as the circuit texture on this panel.
    const auto graph = patterns::generateCircuitPattern(params, SeedTree(plan.intent.seed).indexed("panel-motif", 1u));
    if (!graph.networkContract() || graph.networkContract()->graphId != bay.patternGraphId)
        throw GenerationAdmissionError(AdmissionFailure::Identity, "panel relief graph does not match prepared bay");
    if (graph.edges.empty()) return;
    if (graph.edges.size() > 256u)
        throw GenerationAdmissionError(AdmissionFailure::GeometryBudget, "panel relief exceeds edge limit");
    // With via bosses disabled each edge contributes at most three quads.
    compiler.checkMeshCapacity(graph.edges.size() * 12u, graph.edges.size() * 18u);
    geometry::GraphExtrudeParams extrusion{};
    extrusion.name = "raised_circuit_relief";
    extrusion.extrusionDepth = 0.018f;
    extrusion.includeViaPads = false;
    auto local = geometry::extrudePatternGraphRelief(graph, extrusion);
    if (local.indices.empty()) return;
    const auto& l = plan.layout;
    math::mat4 transform(1.0f);
    transform[0] = math::vec4(bay.attachment.axisU * bay.attachment.halfExtent.x, 0.0f);
    transform[1] = math::vec4(bay.attachment.axisV * bay.attachment.halfExtent.y, 0.0f);
    transform[2] = math::vec4(bay.attachment.normal, 0.0f);
    transform[3] = math::vec4(bay.attachment.origin + bay.attachment.normal * 0.001f, 1.0f);
    // Invert the texture evaluator's shear so the geometric traces stay on
    // the same circuit lines for every symmetry setting.
    math::mat4 inverseShear(1.0f);
    inverseShear[1][0] = -(1.0f - plan.intent.symmetry) * 0.15f;
    transform = transform * inverseShear;
    scene::MeshData world{};
    world.name = extrusion.name;
    geometry::appendMeshTransformed(world, local, transform);
    const auto mat = material(compiler, "circuit_relief", plan.layout.form.emissivePrimary * 0.45f,
                              SemanticMaterialRole::PrimaryDielectric, 0.40f);
    const auto mesh = finishMesh(compiler, std::move(world), l.lightRig);
    compiler.addObject("raised_circuit_relief", mesh, mat, math::mat4(1.0f), false);
}

void architecture(SceneCompiler& compiler, const WorldPlan& plan, core::TaskGraph* workers,
                  surfaces::SurfaceBakeCache* cache, const DomainRealization& realization) {
    const auto& l = plan.layout;
    configureLighting(compiler, plan);
    const float w = l.hallHalfWidth, d = l.hallHalfDepth, h = l.ceilingHeight;
    const float floor = l.floorY, z = l.centerZ;
    const bool bioCyber = plan.intent.preset == WorldPreset::BioCyber;
    const bool mineralRiver = plan.intent.preset == WorldPreset::MineralRiverSanctuary;
    const bool contemplative = plan.intent.preset == WorldPreset::ContemplativeSanctuary;
    const unsigned reliefMotif = (contemplative || mineralRiver) ? 0u : 1u;
    std::array<bool, 3> needed{};
    const PreparedWallBay* reliefBay = nullptr;
    const PreparedWallBay* riverReliefBay = nullptr;
    for (const auto& bay : l.wallBays) {
        if (bay.motif >= needed.size())
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid prepared wall motif");
        if (bay.active) needed[bay.motif] = true;
        if (bay.motif == reliefMotif && bay.enabled && (!reliefBay || bay.activationRank < reliefBay->activationRank))
            reliefBay = &bay;
        if (mineralRiver && bay.motif == 1u && bay.enabled &&
            (!riverReliefBay || bay.activationRank < riverReliefBay->activationRank))
            riverReliefBay = &bay;
    }
    std::array<PanelMaterial, 3> panels{};
    for (unsigned i = 0; i < panels.size(); ++i)
        if (needed[i]) panels[i] = panelMaterial(compiler, plan, i, workers, cache, realization);
    const bool flow = plan.intent.preset == WorldPreset::FlowSanctuary ||
                      plan.intent.preset == WorldPreset::FlowBridge;
    const auto plainMat = flow ? flowSurfaceMaterial(compiler, plan, false, workers, cache) :
        material(compiler, "plain_structural_panels", l.form.timberPrimary,
                 SemanticMaterialRole::ArchitecturalBackdrop, 0.78f);
    const auto frameMat = flow ? flowSurfaceMaterial(compiler, plan, true, workers, cache, true) :
        material(compiler, "structural_frame", bioCyber ? l.form.stonePrimary : l.form.timberDark,
                 SemanticMaterialRole::PrimaryDielectric, 0.62f);
    // Index 3 is the required plain shell; the other batches contain only
    // independently admitted optional motifs.
    const auto append = [flow](scene::MeshData& batch, const math::vec3& center,
                               const math::vec3& half, bool timber) {
        if (flow) appendMetricBox(batch, center, half, timber);
        else appendBox(batch, center, half);
    };
    std::array<scene::MeshData, 4> wall;
    scene::MeshData frame{};
    frame.name = "sanctuary_structural_frame";
    for (unsigned i = 0; i < wall.size(); ++i) wall[i].name = "wall_surface_" + std::to_string(i);
    for (const auto& bay : l.wallBays) {
        const float x = static_cast<float>(bay.side) * w;
        append(wall[bay.active ? bay.motif : 3u], {x, floor + h * 0.5f, bay.centerZ}, {0.09f, h * 0.5f, bay.length * 0.5f}, false);
        append(frame, {x - bay.side * 0.13f, floor + h * 0.5f, bay.nearZ}, {0.14f, h * 0.5f, 0.13f}, true);
        append(frame, {x - bay.side * 0.13f, floor + h * 0.76f, bay.centerZ}, {0.14f, 0.10f, bay.length * 0.5f}, true);
    }
    for (int end : {-1, 1}) {
        const float ez = z + static_cast<float>(end) * d;
        const bool portal = end == 1 && plan.intent.openPortal;
        if (portal) {
            const float halfSide = (w - 2.2f) * 0.5f;
            append(wall[3], {-2.2f - halfSide, floor + h * 0.5f, ez}, {halfSide, h * 0.5f, 0.09f}, false);
            append(wall[3], { 2.2f + halfSide, floor + h * 0.5f, ez}, {halfSide, h * 0.5f, 0.09f}, false);
            append(frame, {0.0f, floor + h - 0.3f, ez}, {2.2f, 0.3f, 0.14f}, true);
        } else {
            append(wall[3], {0.0f, floor + h * 0.5f, ez}, {w, h * 0.5f, 0.09f}, false);
        }
        append(frame, {0.0f, floor + h - 0.18f, ez}, {w, 0.18f, 0.18f}, true);
    }
    if (plan.intent.preset == WorldPreset::FlowBridge) {
        // Forward bulkhead frames the training sightline without entering it.
        const float front = z - d + 0.20f;
        for (float side : {-1.0f, 1.0f})
            append(frame, {side * 4.0f, floor + h * 0.5f, front}, {0.18f, h * 0.5f, 0.18f}, true);
        append(frame, {0.0f, floor + h - 0.65f, front}, {4.18f, 0.18f, 0.18f}, true);
    }
    // Sky is an explicit background choice independent of vegetation density.
    if (plan.intent.starfield) {
        const float sideHalf = (w - 2.0f) * 0.5f;
        append(wall[3], {-2.0f - sideHalf, floor + h, z}, {sideHalf, 0.12f, d}, false);
        append(wall[3], { 2.0f + sideHalf, floor + h, z}, {sideHalf, 0.12f, d}, false);
        const float endHalf = (d - 3.0f) * 0.5f;
        append(wall[3], {0.0f, floor + h, z - 3.0f - endHalf}, {2.0f, 0.12f, endHalf}, false);
        append(wall[3], {0.0f, floor + h, z + 3.0f + endHalf}, {2.0f, 0.12f, endHalf}, false);
    } else {
        append(wall[3], {0.0f, floor + h, z}, {w, 0.12f, d}, false);
    }
    for (unsigned i = 0; i < wall.size(); ++i) {
        if (wall[i].indices.empty()) continue;
        const auto mesh = finishMesh(compiler, std::move(wall[i]), l.lightRig, SemanticMaterialRole::ArchitecturalBackdrop);
        if (i < 3u && panels[i].breathing)
            compiler.addLivingObject("masked_breathing_panels", mesh, panels[i].material, panels[i].channel);
        else
            compiler.addObject("wall_surface_" + std::to_string(i), mesh,
                               i == 3u ? plainMat : panels[i].material, math::mat4(1.0f), false);
    }
    const auto mesh = finishMesh(compiler, std::move(frame), l.lightRig);
    compiler.addObject("structural_frame", mesh, frameMat);
    if (realization.microdetailEnabled && reliefBay && reliefBay->active) emitPanelRelief(compiler, plan, *reliefBay);
    if (realization.microdetailEnabled && riverReliefBay && riverReliefBay->active) emitPanelRelief(compiler, plan, *riverReliefBay);
    emitConduit(compiler, plan, realization);
}

// A diagonal brace between two points on one side-wall plane.
void appendSideBrace(scene::MeshData& mesh, const math::vec3& a, const math::vec3& b) {
    const auto delta = b - a;
    const float length = glm::length(delta);
    if (length <= 1.0e-4f) return;
    auto brace = geometry::buildArchitecturalBox("hangar_brace", {0.11f, length * 0.5f, 0.11f});
    auto transform = glm::translate(math::mat4(1.0f), (a + b) * 0.5f);
    transform = glm::rotate(transform, std::atan2(delta.z, delta.y), math::vec3(1.0f, 0.0f, 0.0f));
    geometry::appendMeshTransformed(mesh, brace, transform);
}

void hangarArchitecture(SceneCompiler& compiler, const WorldPlan& plan, core::TaskGraph* workers,
                        surfaces::SurfaceBakeCache* cache, const DomainRealization& realization) {
    const auto& l = plan.layout;
    configureLighting(compiler, plan);
    const float floor = l.floorY, h = l.ceilingHeight, z = l.centerZ;
    const float w = l.hallHalfWidth, d = l.hallHalfDepth;
    bool anyPattern = false;
    const PreparedWallBay* reliefBay = nullptr;
    for (const auto& bay : l.wallBays) {
        anyPattern = anyPattern || bay.active;
        if (bay.motif == 1u && bay.enabled && (!reliefBay || bay.activationRank < reliefBay->activationRank))
            reliefBay = &bay;
    }
    PanelMaterial patterned{};
    if (anyPattern) patterned = panelMaterial(compiler, plan, 1u, workers, cache, realization);
    const auto plainMat = material(compiler, "hangar_plain_bulkhead", l.form.timberPrimary,
                                   SemanticMaterialRole::ArchitecturalBackdrop);
    const auto trussMat = material(compiler, "hangar_graphite_trusses", {0.10f, 0.13f, 0.17f},
                                   SemanticMaterialRole::PrimaryDielectric, 0.56f);
    std::array<scene::MeshData, 2> bulkheads{};
    scene::MeshData trusses{};
    bulkheads[0].name = "hangar_plain_bulkheads";
    bulkheads[1].name = "hangar_patterned_bulkheads";
    trusses.name = "hangar_trusses";
    for (const auto& bay : l.wallBays) {
        const float x = static_cast<float>(bay.side) * w;
        appendBox(bulkheads[bay.active ? 1u : 0u], {x, floor + h * 0.5f, bay.centerZ},
                  {0.12f, h * 0.5f, bay.length * 0.5f});
        appendBox(trusses, {x - bay.side * 0.22f, floor + h * 0.5f, bay.nearZ},
                  {0.18f, h * 0.5f, 0.18f});
        appendSideBrace(trusses, {x - bay.side * 0.25f, floor + 0.35f, bay.nearZ},
                        {x - bay.side * 0.25f, floor + h - 0.35f, bay.nearZ + bay.length});
        if (bay.side < 0)
            appendBox(trusses, {0.0f, floor + h - 0.20f, bay.nearZ}, {w, 0.18f, 0.16f});
    }
    const float back = z - d;
    appendBox(bulkheads[0], {0.0f, floor + h * 0.5f, back}, {w, h * 0.5f, 0.12f});
    const float front = z + d;
    const bool openVista = plan.intent.starfield || plan.intent.openPortal;
    if (openVista) {
        const float sideHalf = (w - 3.0f) * 0.5f;
        appendBox(bulkheads[0], {-3.0f - sideHalf, floor + h * 0.5f, front}, {sideHalf, h * 0.5f, 0.12f});
        appendBox(bulkheads[0], { 3.0f + sideHalf, floor + h * 0.5f, front}, {sideHalf, h * 0.5f, 0.12f});
        appendBox(trusses, {0.0f, floor + h - 0.22f, front}, {w, 0.22f, 0.20f});
    } else {
        appendBox(bulkheads[0], {0.0f, floor + h * 0.5f, front}, {w, h * 0.5f, 0.12f});
    }
    appendBox(bulkheads[0], {0.0f, floor + h, z}, {w, 0.12f, d});
    const auto plainMesh = finishMesh(compiler, std::move(bulkheads[0]), l.lightRig,
                                      SemanticMaterialRole::ArchitecturalBackdrop);
    compiler.addObject("hangar_plain_bulkheads", plainMesh, plainMat, math::mat4(1.0f), false);
    if (anyPattern) {
        const auto patternMesh = finishMesh(compiler, std::move(bulkheads[1]), l.lightRig,
                                            SemanticMaterialRole::ArchitecturalBackdrop);
        if (patterned.breathing)
            compiler.addLivingObject("hangar_masked_bulkheads", patternMesh, patterned.material, patterned.channel);
        else
            compiler.addObject("hangar_patterned_bulkheads", patternMesh, patterned.material, math::mat4(1.0f), false);
    }
    const auto trussMesh = finishMesh(compiler, std::move(trusses), l.lightRig);
    compiler.addObject("hangar_trusses", trussMesh, trussMat);
    if (realization.microdetailEnabled && reliefBay && reliefBay->active) emitPanelRelief(compiler, plan, *reliefBay);
    emitConduit(compiler, plan, realization);
}

#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
// A shallow, cambered diamond gives each phyllotactic organ its own normal
// and silhouette without requiring an alpha-cutout texture.
void appendOrgan(scene::MeshData& mesh, const math::vec3& base,
                 const math::vec3& axis, const math::vec3& lateral,
                 float length, float width, float camber) {
    const auto normal = glm::normalize(glm::cross(lateral, axis));
    const auto start = static_cast<std::uint32_t>(mesh.vertices.size());
    const math::vec3 points[] = {base, base + axis * (length * 0.5f) + lateral * width,
        base + axis * length, base + axis * (length * 0.5f) - lateral * width,
        base + axis * (length * 0.55f) + normal * camber};
    for (const auto& p : points) {
        scene::Vertex vertex{};
        vertex.position = p;
        vertex.normal = normal;
        vertex.uv = {0.5f, 0.5f};
        vertex.color = math::vec4(1.0f);
        vertex.tangent = math::vec4(lateral, 1.0f);
        mesh.vertices.push_back(vertex);
    }
    for (const auto i : {0u, 1u, 4u, 1u, 2u, 4u, 2u, 3u, 4u, 3u, 0u, 4u})
        mesh.indices.push_back(start + i);
}

float basinSupportHeight(const std::vector<math::vec3>& positions, std::size_t basin,
                         std::uint32_t nx, std::uint32_t nz, const math::vec2& xz) {
    const std::size_t stride = static_cast<std::size_t>(nx) + 1u;
    const std::size_t base = basin * stride * (static_cast<std::size_t>(nz) + 1u);
    for (std::uint32_t z = 0; z < nz; ++z) {
        for (std::uint32_t x = 0; x < nx; ++x) {
            const auto i = base + static_cast<std::size_t>(z) * stride + x;
            const auto& p00 = positions[i];
            const auto& p10 = positions[i + 1u];
            const auto& p01 = positions[i + stride];
            const auto& p11 = positions[i + stride + 1u];
            if (xz.x < p00.x || xz.x > p10.x || xz.y < p00.z || xz.y > p01.z) continue;
            const float u = (xz.x - p00.x) / (p10.x - p00.x);
            const float v = (xz.y - p00.z) / (p01.z - p00.z);
            // The support mesh uses diagonal (00,11); interpolate on the
            // actual indexed triangle, not the unmeshed analytic heightfield.
            return v >= u ? (1.0f - v) * p00.y + (v - u) * p01.y + u * p11.y
                          : (1.0f - u) * p00.y + v * p11.y + (u - v) * p10.y;
        }
    }
    throw GenerationAdmissionError(AdmissionFailure::Placement, "attachment is outside generated basin mesh");
}

struct FlowerParts { scene::MeshData stem; scene::MeshData petals; };

FlowerParts makeSmallFlower(SceneCompiler& compiler, const SeedTree& seed,
                            std::uint32_t complexity, bool lotus, const DomainRealization& realization) {
    FlowerParts out{};
    out.stem.name = lotus ? "lotus_stem" : "forest_flower_stem";
    out.petals.name = lotus ? "lotus_petals" : "forest_flower_petals";
    geometry::TubeSweepParams sweep{};
    sweep.name = out.stem.name;
    sweep.radialSegments = realization.secondaryRadialSegments;
    sweep.maxChordError = realization.maxChordError;
    sweep.maxAdaptiveSamples = 128u;
    sweep.admissionCompiler = &compiler;
    using Point = math2B::ParallelTransportSpline::ControlPoint;
    const math2B::ParallelTransportSpline stem(std::vector<Point>{
        {{0.0f, 0.0f, 0.0f}, 0.016f}, {{0.018f, 0.19f, 0.0f}, 0.013f},
        {{-0.01f, 0.37f, 0.02f}, 0.009f}}, 2u, {0.0f, 0.0f, 1.0f},
        sweep.maxChordError, sweep.maxAdaptiveSamples);
    geometry::appendSweptSpline(out.stem, stem, sweep);
    patterns::PhyllotaxisParams params{};
    params.organCount = 9u + 4u * complexity;
    params.outerRadius = lotus ? 0.09f : 0.06f;
    params.cupHeight = lotus ? 0.08f : 0.04f;
    params.innerPitchRadians = 0.25f;
    params.outerPitchRadians = lotus ? 1.20f : 0.95f;
    for (const auto& organ : patterns::generatePhyllotaxisSpiral(params, seed)) {
        if (!retainSecondaryOrgan(seed.child("organ-ranks"), organ.index, realization.secondaryLeafFraction)) continue;
        appendOrgan(out.petals, math::vec3(-0.01f, 0.37f, 0.02f) + organ.position,
                    organ.radialDir, organ.tangent, (lotus ? 0.24f : 0.18f) * organ.scale,
                    (lotus ? 0.075f : 0.045f) * organ.scale, 0.012f);
    }
    return out;
}
#endif

void applyStonePatina(scene::MeshData& mesh, float amount) {
    // Object-local variation is shareable across instances; the prepared form
    // already controls the broad stone palette and this adds actual mottling.
    for (auto& vertex : mesh.vertices) {
        const auto& p = vertex.position;
        const float noise = 0.5f + 0.5f * std::sin(7.0f * p.x + 5.0f * p.z) *
                                         std::sin(8.0f * p.y - 3.0f * p.z);
        const float coverage = std::clamp((noise - 0.42f) * 1.8f, 0.0f, 1.0f) *
                               std::clamp(amount, 0.0f, 1.0f) * 0.45f;
        const math::vec3 tinted = glm::mix(math::vec3(vertex.color), math::vec3(0.32f, 0.54f, 0.26f), coverage);
        vertex.color = math::vec4(tinted, vertex.color.w);
    }
}

#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
struct StonePlacement { std::uint32_t id; math::mat4 transform; };

void emitStoneMoss(SceneCompiler& compiler, const WorldPlan& plan, StoneRegion region,
                   const scene::MeshData& parent, const std::vector<StonePlacement>& placements) {
    std::vector<math::mat4> selected;
    for (const auto& anchor : plan.layout.mossAnchors) {
        if (anchor.region != region || !anchor.selected) continue;
        if (anchor.kind != MossAttachmentKind::PrototypeTop)
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "unsupported moss attachment");
        const auto parentPlacement = std::find_if(placements.begin(), placements.end(),
            [&](const StonePlacement& p) { return p.id == anchor.parentStoneId; });
        if (parentPlacement == placements.end())
            throw GenerationAdmissionError(AdmissionFailure::Placement, "moss parent stone is absent");
        selected.push_back(parentPlacement->transform);
    }
    if (selected.empty()) return;
    compiler.checkMeshCapacity(parent.indices.size(), parent.indices.size());
    float maxY = -std::numeric_limits<float>::infinity();
    for (const auto& vertex : parent.vertices) maxY = std::max(maxY, vertex.position.y);
    scene::MeshData moss{};
    moss.name = "stone_moss_surface";
    for (std::size_t i = 0; i + 2u < parent.indices.size(); i += 3u) {
        const auto& a = parent.vertices[parent.indices[i]];
        const auto& b = parent.vertices[parent.indices[i + 1u]];
        const auto& c = parent.vertices[parent.indices[i + 2u]];
        if ((a.position.y + b.position.y + c.position.y) / 3.0f < maxY - 0.30f) continue;
        const auto first = static_cast<std::uint32_t>(moss.vertices.size());
        for (const auto* source : {&a, &b, &c}) {
            auto vertex = *source;
            // A thin raised shell follows the actual prototype triangles, so
            // every patch has an explicit stone parent and no guessed height.
            vertex.position += vertex.normal * 0.018f;
            vertex.color = math::vec4(1.0f);
            moss.vertices.push_back(vertex);
        }
        moss.indices.insert(moss.indices.end(), {first, first + 1u, first + 2u});
    }
    if (moss.indices.empty())
        throw GenerationAdmissionError(AdmissionFailure::Placement, "stone has no suitable top triangles");
    const auto mat = material(compiler, "stone_moss", {0.20f, 0.43f, 0.18f},
                              SemanticMaterialRole::PrimaryDielectric, 0.94f);
    const auto mesh = finishPrototype(compiler, std::move(moss));
    compiler.addInstancedObject("stone_moss", mesh, mat, std::move(selected));
}
#endif

void garden(SceneCompiler& compiler, const WorldPlan& plan, const SeedTree& seed,
            core::TaskGraph* workers, surfaces::SurfaceBakeCache* cache,
            const DomainRealization& realization) {
    const auto& l = plan.layout;
    if (l.basins.size() != 2u)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "missing prepared garden basins");
    const bool contemplative = plan.intent.preset == WorldPreset::ContemplativeSanctuary;
    scene::MaterialIndex sandMat = scene::kInvalidIndex;
    if (contemplative) {
        surfaces::TextureBakeParams waveBake{};
        waveBake.width = waveBake.height = 128u;
        waveBake.dimensionPolicy = surfaces::TextureDimensionPolicy::RequirePowerOfTwo;
        waveBake.samplesPerAxis = 1u;
        waveBake.bakeNormalAndOrm = !compiler.budget().selectiveUnlitArchitecture;
        waveBake.seamlessWrap = true;
        waveBake.maxWorkingBytes = 8ull * 1024u * 1024u;
        patterns::PatternGenerationLimits waveLimits{};
        waveLimits.maxWorkUnits = 8'000'000u;
        waveLimits.maxWorkingBytes = waveBake.maxWorkingBytes;
        patterns::WaveInterferenceParams waveParams{};
        waveParams.preset = patterns::WavePreset::NodalPlate;
        surfaces::PatternSurfaceStyle plate{};
        plate.backgroundLinear = l.form.sandTint * 0.90f;
        plate.backgroundRoughness = 0.92f;
        surfaces::FieldBandStyle bands{};
        bands.bandLinear = l.form.sandTint * 1.06f;
        bands.bandRoughness = 0.96f;
        bands.bandHeight = 0.002f;
        bands.halfWidth = 0.022f;
        bands.edgeSoftness = 0.008f;
        bands.antinodeShade = 0.16f;
        auto bakedWave = surfaces::bakeWaveSurface(
            waveParams, seed.child("wave-sand"), plate, bands, waveBake, waveLimits, workers, cache);
        if (bakedWave) {
            const auto waveTex = surfaces::registerBakedTextures(
                compiler, "procedural2B://successor/" + std::to_string(plan.intent.seed) + "/sanctuary_wave_sand",
                bakedWave->textures, true);
            SemanticMaterialSpec spec{};
            spec.name = "raked_sand";
            spec.role = SemanticMaterialRole::ArchitecturalBackdrop;
            spec.baseColorFactor = {1.0f, 1.0f, 1.0f, 1.0f};
            spec.roughnessFactor = 0.95f;
            spec.baseColorTex = waveTex.baseColorTex;
            spec.normalTex = waveTex.normalTex;
            spec.metallicRoughnessTex = waveTex.ormTex;
            spec.occlusionTex = waveTex.ormTex;
            sandMat = compiler.addSemanticMaterial(spec);
        }
    }
    if (sandMat == scene::kInvalidIndex) {
        sandMat = material(compiler, "raked_sand", l.form.sandTint,
                           SemanticMaterialRole::ArchitecturalBackdrop, 0.95f);
    }
    patterns::ZenSandFieldParams sandParams{};
    sandParams.rakeStyle = contemplative ? patterns::ZenRakeStyle::ConcentricSanctum
                                         : patterns::ZenRakeStyle::MeanderingStream;
    sandParams.grooveWavelength = contemplative ? 0.24f : 0.21f;
    sandParams.grooveAmplitude = 0.016f;
    sandParams.analyticalGradient = contemplative ||
        plan.intent.preset == WorldPreset::MineralRiverSanctuary;
    std::vector<const PreparedStone*> stones;
    for (const auto& stone : l.gardenStones) {
        if (!stone.selected) continue;
        stones.push_back(&stone);
        sandParams.stones.push_back({{stone.position.x, stone.position.z},
                                     {stone.scale.x, stone.scale.z}, stone.yaw, 0.035f});
    }
    const patterns::ZenSandField sand(sandParams, seed.child("sand"));
    scene::MeshData sandMesh{};
    sandMesh.name = "raked_garden_basins";
    // One canonical support triangulation keeps child attachment transforms
    // identical across profiles; representation changes must preserve it.
    constexpr std::uint32_t cellsX = 12u;
    constexpr std::uint32_t cellsZ = 48u;
    compiler.checkMeshCapacity(l.basins.size() * (static_cast<std::size_t>(cellsX) + 1u) * (cellsZ + 1u),
                               l.basins.size() * static_cast<std::size_t>(cellsX) * cellsZ * 6u);
    for (const auto& basin : l.basins) {
        geometry::appendMeshTransformed(sandMesh, geometry::buildZenSandBasinMesh(
            "garden_basin_" + std::to_string(basin.id), sand, basin.minXZ, basin.maxXZ,
            cellsX, cellsZ, basin.elevation));
    }
#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
    std::vector<math::vec3> supportPositions;
    if (plan.intent.botany > 0.0f && plan.intent.density > 0.0f) {
        supportPositions.reserve(sandMesh.vertices.size());
        for (const auto& vertex : sandMesh.vertices) supportPositions.push_back(vertex.position);
    }
#endif
    const auto sandIndex = finishMesh(compiler, std::move(sandMesh), l.lightRig,
                                      SemanticMaterialRole::ArchitecturalBackdrop);
    compiler.addObject("raked_garden_sand", sandIndex, sandMat, math::mat4(1.0f), false);
    if (!stones.empty()) {
        const auto rockMat = material(compiler, "garden_stone", l.form.stonePrimary,
                                      SemanticMaterialRole::PrimaryDielectric, 0.89f);
        auto rockMesh = geometry::buildZenBoulderMesh("garden_rock_prototype", {1.0f, 1.0f, 1.0f},
                                                     8u, 12u, seed.child("rock_shape"));
        applyStonePatina(rockMesh, plan.intent.patina);
        std::vector<math::mat4> transforms;
        transforms.reserve(stones.size());
#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
        std::vector<StonePlacement> mossParents;
        mossParents.reserve(stones.size());
#endif
        for (const auto* stone : stones) {
            auto transform = glm::translate(math::mat4(1.0f), stone->position);
            transform = glm::rotate(transform, stone->yaw, math::vec3(0.0f, 1.0f, 0.0f));
            transform = glm::scale(transform, stone->scale);
            transforms.push_back(transform);
#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
            mossParents.push_back({stone->id, transform});
#endif
        }
#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
        if (realization.microdetailEnabled) emitStoneMoss(compiler, plan, StoneRegion::Garden, rockMesh, mossParents);
#endif
        const auto rockIndex = finishPrototype(compiler, std::move(rockMesh));
        compiler.addInstancedObject("garden_stones", rockIndex, rockMat, std::move(transforms));
    }

#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
    // A fixed set of independent prototypes keeps candidate geometry stable as
    // density changes. Shared primitives are admitted by the botany capability.
    const float active = std::clamp(plan.intent.density * plan.intent.botany * 0.5f, 0.0f, 1.0f);
    std::array<std::vector<math::mat4>, 3> plants;
    for (const auto& candidate : l.candidates) {
        if (candidate.activationRank >= active) continue;
        const auto species = candidate.species % 3u;
        // Attach the plant to its planned basin rather than the deck plane.
        const BasinFootprint* basin = nullptr;
        std::size_t basinIndex = 0u;
        for (std::size_t i = 0; i < l.basins.size(); ++i) {
            const auto& b = l.basins[i];
            if (candidate.position.x >= b.minXZ.x && candidate.position.x <= b.maxXZ.x &&
                candidate.position.z >= b.minXZ.y && candidate.position.z <= b.maxXZ.y) {
                basin = &b; basinIndex = i; break;
            }
        }
        if (!basin) throw GenerationAdmissionError(AdmissionFailure::Placement, "botanical candidate lacks prepared basin");
        auto position = candidate.position;
        position.y = basinSupportHeight(supportPositions, basinIndex, cellsX, cellsZ, {position.x, position.z});
        auto t = glm::translate(math::mat4(1.0f), position);
        t = glm::rotate(t, candidate.yaw, math::vec3(0.0f, 1.0f, 0.0f));
        plants[species].push_back(t);
    }
    const bool anyPlant = !plants[0].empty() || !plants[1].empty() || !plants[2].empty();
    if (!anyPlant) return;
    const auto bark = material(compiler, "plant_stems", {0.27f, 0.20f, 0.12f},
                               SemanticMaterialRole::PrimaryDielectric, 0.86f);
    SemanticMaterialSpec leafSpec{};
    leafSpec.name = "plant_foliage";
    leafSpec.baseColorFactor = {0.18f, 0.43f, 0.22f, 1.0f};
    leafSpec.roughnessFactor = 0.72f;
    leafSpec.doubleSided = true;
    const auto leaf = compiler.addSemanticMaterial(leafSpec);
    leafSpec.name = "flower_petals";
    leafSpec.baseColorFactor = {0.75f, 0.44f, 0.60f, 1.0f};
    leafSpec.roughnessFactor = 0.52f;
    const auto bloom = compiler.addSemanticMaterial(leafSpec);
    for (unsigned species = 0; species < plants.size(); ++species) {
        if (plants[species].empty()) continue;
        scene::MeshData stems{}, leaves{};
        stems.name = "plant_stem_prototype_" + std::to_string(species);
        leaves.name = "plant_leaf_prototype_" + std::to_string(species);
        geometry::TubeSweepParams sweep{};
        sweep.name = stems.name;
        sweep.radialSegments = species == 0u ? 6u : realization.secondaryRadialSegments;
        sweep.splineSubdivisions = 1u;
        sweep.maxChordError = realization.maxChordError;
        sweep.maxAdaptiveSamples = 128u;
        sweep.admissionCompiler = &compiler;
        patterns::PhyllotaxisParams phyllo{};
        phyllo.organCount = species == 0u ? 6u + 2u * plan.intent.morphologyComplexity
                                          : 15u + 6u * plan.intent.morphologyComplexity;
        phyllo.outerRadius = species == 0u ? 0.12f : 0.16f;
        phyllo.innerRadiusOffset = 0.015f;
        phyllo.cupHeight = 0.025f;
        const auto organs = patterns::generatePhyllotaxisSpiral(phyllo, seed.indexed("organs", species));
        if (species == 0u) {
            // Canonical space-colonization skeleton: its attractor universe and
            // morphology do not depend on density or tier. Candidate selection
            // instances this same tree without regenerating its branches.
            patterns::SpaceColonizationParams growth{};
            growth.attractorMin = {-0.62f, 0.55f, -0.62f};
            growth.attractorMax = {0.62f, 1.65f, 0.62f};
            growth.maxAttractors = 56u + 24u * plan.intent.morphologyComplexity;
            growth.maxIterations = 48u;
            growth.maxNodes = 80u + 20u * plan.intent.morphologyComplexity;
            growth.strictForestTopology = true;
            growth.influenceRadius = 0.6f;
            growth.killRadius = 0.12f;
            growth.stepLength = 0.105f;
            growth.tropismWeight = 0.28f - 0.20f * plan.intent.organicCurvature;
            growth.curlJitterWeight = 0.02f + 0.12f * plan.intent.organicCurvature;
            growth.tipRadius = 0.012f;
            growth.maxRootRadius = 0.095f;
            const auto graph = patterns::generateSpaceColonization(growth, seed.child("bonsai_skeleton"));
            stems = geometry::sweepPatternGraph(graph, sweep);
            std::size_t tips = 0u;
            for (const auto& node : graph.nodes) {
                if (node.kind != math2B::PatternNodeKind::Tip || tips == 12u) continue;
                ++tips;
                for (const auto& organ : organs) {
                    appendOrgan(leaves, node.position + organ.position,
                                organ.radialDir, organ.tangent,
                                0.22f * organ.scale, 0.055f * organ.scale, 0.012f);
                }
            }
            if (tips == 0u && !graph.nodes.empty()) {
                for (const auto& organ : organs)
                    appendOrgan(leaves, graph.nodes.back().position + organ.position,
                                organ.radialDir, organ.tangent,
                                0.22f * organ.scale, 0.055f * organ.scale, 0.012f);
            }
        } else if (species == 1u) {
            // Three curved, segmented culms; a fixed golden-angle leaf set is
            // attached along them and remains static until a wind bound exists.
            using Point = math2B::ParallelTransportSpline::ControlPoint;
            sweep.bambooInternodeLength = 0.32f;
            sweep.sampleBambooNodes = true;
            sweep.maxAxialSamples = 256u;
            for (int k = 0; k < 3; ++k) {
                const float x = (static_cast<float>(k) - 1.0f) * 0.16f;
                const float bend = (static_cast<float>(k) - 1.0f) *
                                   (0.08f + 0.16f * plan.intent.organicCurvature);
                const math2B::ParallelTransportSpline culm(std::vector<Point>{
                    {{x, 0.0f, 0.0f}, 0.035f}, {{x + bend * 0.2f, 0.75f, 0.02f}, 0.031f},
                    {{x + bend * 0.6f, 1.5f, 0.04f}, 0.024f}, {{x + bend, 2.2f, 0.10f}, 0.012f}},
                    3u, {0.0f, 0.0f, 1.0f}, sweep.maxChordError, sweep.maxAdaptiveSamples);
                geometry::appendSweptSpline(stems, culm, sweep);
            }
            for (const auto& organ : organs) {
                if (!retainSecondaryOrgan(seed.indexed("secondary-organ-ranks", species), organ.index,
                                          realization.secondaryLeafFraction)) continue;
                const float k = static_cast<float>(organ.index % 3u) - 1.0f;
                const float y = 0.9f + 1.1f * organ.normalizedIndex;
                const float bend = 0.08f + 0.16f * plan.intent.organicCurvature;
                const math::vec3 base{k * 0.16f + k * bend * 0.6f * (y / 2.2f), y, 0.03f};
                appendOrgan(leaves, base, organ.radialDir, organ.tangent,
                            0.38f * organ.scale, 0.045f * organ.scale, 0.012f);
            }
        } else {
            // A swept flower stalk carries a cupped whorl of golden-angle petals.
            using Point = math2B::ParallelTransportSpline::ControlPoint;
            const math2B::ParallelTransportSpline stalk(std::vector<Point>{
                {{0.0f, 0.0f, 0.0f}, 0.025f}, {{0.02f, 0.28f, 0.0f}, 0.020f},
                {{-0.02f, 0.60f, 0.02f}, 0.012f}},
                3u, {0.0f, 0.0f, 1.0f}, sweep.maxChordError, sweep.maxAdaptiveSamples);
            geometry::appendSweptSpline(stems, stalk, sweep);
            for (const auto& organ : organs) {
                if (!retainSecondaryOrgan(seed.indexed("secondary-organ-ranks", species), organ.index,
                                          realization.secondaryLeafFraction)) continue;
                appendOrgan(leaves, math::vec3(-0.02f, 0.60f, 0.02f) + organ.position,
                            organ.radialDir, organ.tangent,
                            0.27f * organ.scale, 0.085f * organ.scale, 0.018f);
            }
        }
        if (stems.indices.empty() || leaves.indices.empty())
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "botanical prototype has no drawable geometry");
        const auto stemMesh = finishPrototype(compiler, std::move(stems));
        const auto leafMesh = finishPrototype(compiler, std::move(leaves));
        compiler.addInstancedObject("plant_stems_" + std::to_string(species), stemMesh, bark, plants[species]);
        compiler.addInstancedObject("plant_canopy_" + std::to_string(species), leafMesh,
                                    species == 2u ? bloom : leaf, std::move(plants[species]));
    }
    if (!realization.microdetailEnabled) return;
    std::array<std::vector<math::mat4>, 2> children;
    for (const auto& child : l.gardenChildren) {
        if (!child.selected) continue;
        const auto parent = std::find_if(l.candidates.begin(), l.candidates.end(),
            [&](const BotanicalCandidate& c) { return c.id == child.parentCandidateId; });
        if (!child.parentSelected || parent == l.candidates.end() || parent->activationRank >= active)
            throw GenerationAdmissionError(AdmissionFailure::Placement, "garden child has no admitted parent");
        std::size_t basinIndex = l.basins.size();
        for (std::size_t i = 0; i < l.basins.size(); ++i) {
            const auto& b = l.basins[i];
            if (child.xz.x >= b.minXZ.x && child.xz.x <= b.maxXZ.x &&
                child.xz.y >= b.minXZ.y && child.xz.y <= b.maxXZ.y) { basinIndex = i; break; }
        }
        if (basinIndex == l.basins.size())
            throw GenerationAdmissionError(AdmissionFailure::Placement, "garden child lacks a basin support");
        const float y = basinSupportHeight(supportPositions, basinIndex, cellsX, cellsZ, child.xz);
        auto transform = glm::translate(math::mat4(1.0f), math::vec3(child.xz.x, y, child.xz.y));
        transform = glm::rotate(transform, child.yaw, math::vec3(0.0f, 1.0f, 0.0f));
        const auto slot = child.role == GardenChildRole::Fern ? 0u :
                          child.role == GardenChildRole::Lotus ? 1u : 2u;
        if (slot >= children.size())
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid garden child role");
        children[slot].push_back(transform);
    }
    if (!children[0].empty()) {
        scene::MeshData fern{};
        fern.name = "garden_fern_rosette";
        patterns::PhyllotaxisParams params{};
        params.organCount = 9u + 4u * plan.intent.morphologyComplexity;
        params.outerRadius = 0.12f;
        params.innerPitchRadians = 0.65f;
        params.outerPitchRadians = 1.25f;
        compiler.checkMeshCapacity(params.organCount * 5u, params.organCount * 12u);
        for (const auto& organ : patterns::generatePhyllotaxisSpiral(params, seed.child("garden_fern"))) {
            if (!retainSecondaryOrgan(seed.child("garden-fern-ranks"), organ.index,
                                      realization.secondaryLeafFraction)) continue;
            appendOrgan(fern, organ.position, organ.radialDir, organ.tangent,
                        0.55f * organ.scale, 0.09f * organ.scale, 0.02f);
        }
        const auto mesh = finishPrototype(compiler, std::move(fern));
        compiler.addInstancedObject("garden_ferns", mesh, leaf, std::move(children[0]));
    }
    if (!children[1].empty()) {
        auto flower = makeSmallFlower(compiler, seed.child("garden_lotus"),
                                      plan.intent.morphologyComplexity, true, realization);
        const auto stem = finishPrototype(compiler, std::move(flower.stem));
        const auto petals = finishPrototype(compiler, std::move(flower.petals));
        compiler.addInstancedObject("garden_lotus_stems", stem, bark, children[1]);
        compiler.addInstancedObject("garden_lotus_petals", petals, bloom, std::move(children[1]));
    }
#endif
}

// The base field supplies terrain, moisture and analytic dapple. The selected
// canonical trees add an explicit crown-shadow factor; dependent undergrowth
// is evaluated only after that set is known. Adding a tree may alter nearby
// lighting/moisture even when an existing child's transform remains stable.
struct ForestRock {
    std::uint32_t id;
    math::vec3 position;
    math::vec3 scale;
    float yaw;
};

struct ForestFields {
    environment::EcologicalFieldSet base;
#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
    std::vector<const PreparedForestTree*> trees;
#endif
    std::vector<ForestRock> rocks;

    ForestFields(const WorldPlan& plan, const ISpatialKeepoutField& keepout, const SeedTree& seed)
        : base(plan.layout.forestFieldConfig, seed.child("ecology"), &keepout) {
#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
        for (const auto& tree : plan.layout.forestTrees) {
            if (!tree.selected) continue;
            if (!tree.elevation || !std::isfinite(*tree.elevation))
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "forest tree elevation is unresolved");
            trees.push_back(&tree);
        }
#endif
        for (const auto& stone : plan.layout.forestStones) {
            if (!stone.selected) continue;
            if (!stone.elevation || !std::isfinite(*stone.elevation))
                throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "forest stone elevation is unresolved");
            rocks.push_back({stone.id, {stone.xz.x, *stone.elevation, stone.xz.y}, stone.scale, stone.yaw});
        }
    }

    float light(const math::vec2& xz) const {
        float transmission = base.canopyTransmittance(xz);
#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
        for (const auto* tree : trees) {
            const float distance = glm::length(xz - tree->xz);
            const float cover = std::clamp(1.0f - distance / 1.8f, 0.0f, 1.0f);
            transmission *= 1.0f - 0.5f * cover * cover * (3.0f - 2.0f * cover);
        }
#endif
        return std::clamp(transmission, 0.05f, 1.0f);
    }

    float moisture(const math::vec2& xz) const {
        const float baseLight = base.canopyTransmittance(xz);
        float rockShelter = 0.0f;
        for (const auto& rock : rocks) {
            const float distance = glm::length(xz - math::vec2(rock.position.x, rock.position.z));
            const float cover = std::clamp(1.0f - distance / 1.2f, 0.0f, 1.0f);
            rockShelter += 0.08f * cover * cover;
        }
        return std::clamp(base.soilMoisture(xz) + 0.20f * (baseLight - light(xz)) + rockShelter, 0.0f, 1.0f);
    }
};

void appendForestGround(scene::MeshData& mesh, const ForestFields& fields,
                        const GroundFootprint& footprint) {
    const auto nx = footprint.cellsX, nz = footprint.cellsZ;
    const float minX = footprint.minXZ.x, maxX = footprint.maxXZ.x;
    const float minZ = footprint.minXZ.y, maxZ = footprint.maxXZ.y;
    const auto start = static_cast<std::uint32_t>(mesh.vertices.size());
    for (std::uint32_t iz = 0; iz <= nz; ++iz) {
        const float z = glm::mix(minZ, maxZ, static_cast<float>(iz) / nz);
        for (std::uint32_t ix = 0; ix <= nx; ++ix) {
            const float x = glm::mix(minX, maxX, static_cast<float>(ix) / nx);
            const math::vec2 xz{x, z};
            const auto normal = fields.base.terrainNormal(xz);
            const auto tangent = glm::normalize(math::vec3(1.0f, 0.0f, 0.0f) - normal * normal.x);
            const float moisture = fields.moisture(xz);
            const float light = fields.light(xz);
            const auto tint = glm::mix(math::vec3(0.50f, 0.39f, 0.28f),
                                       math::vec3(0.24f, 0.50f, 0.25f), moisture) * (0.55f + 0.45f * light);
            scene::Vertex v{};
            v.position = {x, fields.base.terrainElevation(xz), z};
            v.normal = normal;
            v.uv = {x * 0.25f, z * 0.25f};
            v.color = {tint.x, tint.y, tint.z, 1.0f};
            v.tangent = {tangent.x, tangent.y, tangent.z, 1.0f};
            mesh.vertices.push_back(v);
        }
    }
    const std::uint32_t stride = nx + 1u;
    for (std::uint32_t iz = 0; iz < nz; ++iz) {
        for (std::uint32_t ix = 0; ix < nx; ++ix) {
            const auto i = start + iz * stride + ix;
            mesh.indices.insert(mesh.indices.end(), {i, i + stride, i + 1u,
                                                      i + 1u, i + stride, i + stride + 1u});
        }
    }
}

void forestArchitecture(SceneCompiler& compiler, const WorldPlan& plan,
                        const ISpatialKeepoutField& keepout, const SeedTree& seed,
                        const DomainRealization& realization) {
    configureLighting(compiler, plan);
    const auto& l = plan.layout;
    if (!l.forestClearing)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "forest clearing mask is not prepared");
    const ForestFields fields(plan, keepout, seed);
    const auto groundMat = material(compiler, "forest_loam", {0.50f, 0.53f, 0.39f},
                                    SemanticMaterialRole::PrimaryDielectric, 0.95f);
    scene::MeshData terrain{};
    terrain.name = "forest_clearing_banks";
    if (l.forestGrounds.size() != 2u)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "missing prepared forest ground footprints");
    std::size_t vertices = 0u, indices = 0u;
    for (const auto& footprint : l.forestGrounds) {
        if (footprint.cellsX < 4u || footprint.cellsX > 256u ||
            footprint.cellsZ < 4u || footprint.cellsZ > 256u)
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid forest ground grid");
        vertices += (static_cast<std::size_t>(footprint.cellsX) + 1u) * (footprint.cellsZ + 1u);
        indices += static_cast<std::size_t>(footprint.cellsX) * footprint.cellsZ * 6u;
    }
    compiler.checkMeshCapacity(vertices, indices);
    for (const auto& footprint : l.forestGrounds) appendForestGround(terrain, fields, footprint);
    const auto ground = finishMesh(compiler, std::move(terrain), l.lightRig);
    compiler.addObject("forest_clearing_banks", ground, groundMat, math::mat4(1.0f), false);
#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
    if (fields.trees.empty()) return;

    patterns::SpaceColonizationParams growth{};
    growth.attractorMin = {-0.47f, 1.0f, -0.47f};
    growth.attractorMax = {0.47f, 3.2f, 0.47f};
    growth.maxAttractors = 40u + 16u * plan.intent.morphologyComplexity;
    // Bounded for all 12 instances under the low-tier architecture share,
    // including caps, ground banks and the maximum canopy organ count.
    growth.maxNodes = 32u + 8u * plan.intent.morphologyComplexity;
    growth.strictForestTopology = true;
    growth.maxIterations = 48u;
    growth.stepLength = 0.12f;
    growth.tropismWeight = 0.28f - 0.20f * plan.intent.organicCurvature;
    growth.curlJitterWeight = 0.02f + 0.12f * plan.intent.organicCurvature;
    growth.influenceRadius = 0.7f;
    growth.killRadius = 0.16f;
    growth.tipRadius = 0.015f;
    growth.maxRootRadius = 0.12f;
    growth.surfaceConstraint = [](const math::vec3& p) {
        math::vec3 bounded = p;
        const float radius = glm::length(math::vec2(p.x, p.z));
        if (radius > 0.60f) {
            bounded.x *= 0.60f / radius;
            bounded.z *= 0.60f / radius;
        }
        bounded.y = std::clamp(bounded.y, 0.0f, 3.4f);
        return bounded;
    };
    const auto graph = patterns::generateSpaceColonization(growth, seed.child("canonical_tree"));
    geometry::TubeSweepParams sweep{};
    sweep.name = "forest_tree_trunk";
    sweep.radialSegments = realization.secondaryRadialSegments;
    sweep.splineSubdivisions = 1u;
    sweep.maxChordError = realization.maxChordError;
    sweep.maxAdaptiveSamples = 128u;
    sweep.rootFlareScale = 0.22f;
    sweep.admissionCompiler = &compiler;
    auto trunk = geometry::sweepPatternGraph(graph, sweep);
    scene::MeshData canopy{};
    canopy.name = "forest_tree_canopy";
    patterns::PhyllotaxisParams leafParams{};
    leafParams.organCount = 6u + plan.intent.morphologyComplexity;
    leafParams.outerRadius = 0.12f;
    const auto leaves = patterns::generatePhyllotaxisSpiral(leafParams, seed.child("tree_leaves"));
    std::size_t tips = 0u;
    for (const auto& node : graph.nodes) {
        if (node.kind != math2B::PatternNodeKind::Tip || tips == 8u) continue;
        ++tips;
        for (const auto& leaf : leaves) {
            if (!retainSecondaryOrgan(seed.child("tree-canopy-ranks"), leaf.index, realization.secondaryLeafFraction)) continue;
            appendOrgan(canopy, node.position + leaf.position, leaf.radialDir, leaf.tangent,
                        0.24f * leaf.scale, 0.07f * leaf.scale, 0.012f);
        }
    }
    if (tips == 0u && !graph.nodes.empty()) {
        for (const auto& leaf : leaves) {
            if (!retainSecondaryOrgan(seed.child("tree-canopy-ranks"), leaf.index, realization.secondaryLeafFraction)) continue;
            appendOrgan(canopy, graph.nodes.back().position + leaf.position, leaf.radialDir, leaf.tangent,
                        0.24f * leaf.scale, 0.07f * leaf.scale, 0.012f);
        }
    }
    if (trunk.indices.empty() || canopy.indices.empty())
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "forest tree has no drawable geometry");
    // Reject an escaped skeleton rather than trusting a point-origin keepout.
    // The placement validator still checks every transformed triangle later.
    for (const auto* mesh : {&trunk, &canopy}) {
        for (const auto& v : mesh->vertices) {
            if (!std::isfinite(v.position.x) || !std::isfinite(v.position.y) || !std::isfinite(v.position.z) ||
                glm::length(math::vec2(v.position.x, v.position.z)) > 1.10f)
                throw GenerationAdmissionError(AdmissionFailure::Placement, "forest tree prototype exceeds crown envelope");
        }
    }
    const auto bark = material(compiler, "forest_bark", {0.25f, 0.17f, 0.10f},
                               SemanticMaterialRole::PrimaryDielectric, 0.90f);
    SemanticMaterialSpec leavesSpec{};
    leavesSpec.name = "forest_canopy";
    leavesSpec.baseColorFactor = {0.18f, 0.40f, 0.20f, 1.0f};
    leavesSpec.roughnessFactor = 0.74f;
    leavesSpec.doubleSided = true;
    const auto leafMat = compiler.addSemanticMaterial(leavesSpec);
    const auto trunkMesh = finishPrototype(compiler, std::move(trunk));
    const auto canopyMesh = finishPrototype(compiler, std::move(canopy));
    std::vector<math::mat4> transforms;
    std::vector<math::vec4> tint;
    for (const auto* tree : fields.trees) {
        const math::vec2 xz = tree->xz;
        auto t = glm::translate(math::mat4(1.0f), math::vec3(xz.x, *tree->elevation, xz.y));
        transforms.push_back(glm::rotate(t, tree->yaw, math::vec3(0.0f, 1.0f, 0.0f)));
        const float sun = 0.7f + 0.3f * fields.light(xz);
        tint.emplace_back(sun, sun, sun, 1.0f);
    }
    compiler.addInstancedObject("forest_tree_trunks", trunkMesh, bark, transforms);
    compiler.addInstancedObject("forest_tree_canopies", canopyMesh, leafMat, std::move(transforms), std::move(tint));
#endif
}

void forestGarden(SceneCompiler& compiler, const WorldPlan& plan,
                  const ISpatialKeepoutField& keepout, const SeedTree& seed,
                  const DomainRealization& realization) {
    const auto& l = plan.layout;
    const ForestFields fields(plan, keepout, seed);
    std::vector<math::mat4> rocks;
#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
    std::vector<StonePlacement> mossParents;
#endif
    // The same already-prepared rocks also contribute to local moisture.
    for (const auto& rock : fields.rocks) {
        auto transform = glm::translate(math::mat4(1.0f), rock.position);
        transform = glm::rotate(transform, rock.yaw, math::vec3(0.0f, 1.0f, 0.0f));
        transform = glm::scale(transform, rock.scale);
        rocks.push_back(transform);
#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
        mossParents.push_back({rock.id, transform});
#endif
    }
    if (!rocks.empty()) {
        const auto mat = material(compiler, "forest_stone", l.form.stonePrimary,
                                  SemanticMaterialRole::PrimaryDielectric, 0.9f);
        auto rock = geometry::buildZenBoulderMesh("forest_stone_prototype", {1.0f, 1.0f, 1.0f},
                                                 8u, 12u, seed.child("stone_shape"));
        applyStonePatina(rock, plan.intent.patina);
#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
        if (realization.microdetailEnabled) emitStoneMoss(compiler, plan, StoneRegion::Forest, rock, mossParents);
#endif
        const auto mesh = finishPrototype(compiler, std::move(rock));
        compiler.addInstancedObject("forest_stones", mesh, mat, std::move(rocks));
    }
#if defined(MGFX_HAS_PROC2B_BOTANY) && MGFX_HAS_PROC2B_BOTANY
    if (!realization.microdetailEnabled) return;
    std::vector<math::mat4> ferns;
    std::vector<math::vec4> tints;
    std::vector<math::mat4> flowers;
    std::vector<math::vec4> flowerTints;
    for (const auto& plant : l.forestUndergrowth) {
        const auto parent = std::find_if(fields.trees.begin(), fields.trees.end(),
            [&](const PreparedForestTree* tree) { return tree->id == plant.parentTreeId; });
        if (parent == fields.trees.end()) continue;
        if (!plant.elevation || !std::isfinite(*plant.elevation))
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "forest undergrowth elevation is unresolved");
        const float moisture = fields.moisture(plant.xz), sun = fields.light(plant.xz);
        const float suitability = std::clamp(0.35f + 0.35f * moisture + 0.30f * (1.0f - sun), 0.0f, 1.0f);
        const float admission = std::clamp(plan.intent.density * plan.intent.botany * 0.5f * suitability, 0.0f, 1.0f);
        if (plant.activationRank >= admission) continue;
        auto transform = glm::translate(math::mat4(1.0f), math::vec3(plant.xz.x, *plant.elevation, plant.xz.y));
        transform = glm::rotate(transform, plant.yaw, math::vec3(0.0f, 1.0f, 0.0f));
        const float shade = 0.7f + 0.3f * sun;
        const math::vec4 tint{shade, shade * (0.80f + 0.20f * moisture), shade, 1.0f};
        if (plant.role == ForestUndergrowthRole::Fern) {
            ferns.push_back(transform);
            tints.push_back(tint);
        } else if (plant.role == ForestUndergrowthRole::Flower) {
            flowers.push_back(transform);
            flowerTints.push_back(tint);
        } else {
            throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid forest undergrowth role");
        }
    }
    if (!ferns.empty()) {
        scene::MeshData fern{};
        fern.name = "forest_fern_rosette";
        patterns::PhyllotaxisParams params{};
        params.organCount = 9u + 4u * plan.intent.morphologyComplexity;
        params.outerRadius = 0.12f;
        params.innerPitchRadians = 0.65f;
        params.outerPitchRadians = 1.25f;
        const auto organs = patterns::generatePhyllotaxisSpiral(params, seed.child("fern"));
        for (const auto& organ : organs) {
            if (!retainSecondaryOrgan(seed.child("forest-fern-ranks"), organ.index,
                                      realization.secondaryLeafFraction)) continue;
            appendOrgan(fern, organ.position, organ.radialDir, organ.tangent,
                        0.55f * organ.scale, 0.09f * organ.scale, 0.02f);
        }
        // The wind shader's displacement uses positive local Y. Keep this
        // prototype within the coordinator's explicit 0.6 m pivot envelope.
        for (const auto& vertex : fern.vertices) {
            if (!std::isfinite(vertex.position.y) || vertex.position.y > 0.6f)
                throw GenerationAdmissionError(AdmissionFailure::Placement, "fern exceeds wind pivot envelope");
        }
        SemanticMaterialSpec fernSpec{};
        fernSpec.name = "forest_fern";
        fernSpec.baseColorFactor = {0.18f, 0.48f, 0.20f, 1.0f};
        fernSpec.roughnessFactor = 0.82f;
        fernSpec.doubleSided = true;
        const auto mat = compiler.addSemanticMaterial(fernSpec);
        const auto mesh = finishPrototype(compiler, std::move(fern));
        compiler.addInstancedObject("forest_undergrowth", mesh, mat, std::move(ferns), std::move(tints),
                                    /*castShadows=*/true, /*windSway=*/true);
    }
    if (!flowers.empty()) {
        auto flower = makeSmallFlower(compiler, seed.child("forest_flower"),
                                      plan.intent.morphologyComplexity, false, realization);
        const auto stemMat = material(compiler, "forest_flower_stems", {0.16f, 0.38f, 0.15f},
                                      SemanticMaterialRole::PrimaryDielectric, 0.84f);
        SemanticMaterialSpec petalSpec{};
        petalSpec.name = "forest_flower_petals";
        petalSpec.baseColorFactor = {0.72f, 0.78f, 0.48f, 1.0f};
        petalSpec.roughnessFactor = 0.65f;
        petalSpec.doubleSided = true;
        const auto petalMat = compiler.addSemanticMaterial(petalSpec);
        const auto stem = finishPrototype(compiler, std::move(flower.stem));
        const auto petals = finishPrototype(compiler, std::move(flower.petals));
        compiler.addInstancedObject("forest_flower_stems", stem, stemMat, flowers, flowerTints);
        compiler.addInstancedObject("forest_flower_petals", petals, petalMat,
                                    std::move(flowers), std::move(flowerTints));
    }
#endif
}

void sky(SceneCompiler& compiler, const WorldPlan& plan, const SeedTree& seed) {
    SemanticMaterialSpec starMat{};
    starMat.name = "stars";
    starMat.role = SemanticMaterialRole::LivingLuminaire;
    starMat.baseColorFactor = {0.85f, 0.92f, 1.0f, 1.0f};
    starMat.emissiveFactor = {0.75f, 0.84f, 1.0f};
    starMat.emissiveStrength = 3.6f * plan.intent.emissiveActivity;
    const auto mat = compiler.addSemanticMaterial(starMat);
    auto star = geometry::buildZenBoulderMesh("star_prototype", {0.045f, 0.045f, 0.045f}, 4u, 6u,
                                             seed.child("star_shape"));
    const auto mesh = finishPrototype(compiler, std::move(star));
    std::vector<math::mat4> instances;
    // The boulder generator clamps to at least 6x8 (96 triangles); 48 stars
    // fit the low tier's 10% expanded-triangle allowance.
    const std::uint32_t count = compiler.budget().tier == PerformanceTier::Low ? 48u : 96u;
    instances.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        auto rng = seed.indexed("star", i).stream();
        auto direction = rng.unitSphere();
        direction.y = std::abs(direction.y);
        const auto position = math::vec3(0.0f, plan.layout.floorY + plan.layout.ceilingHeight + 4.0f,
                                         plan.layout.centerZ) + direction * rng.range(22.0f, 35.0f);
        instances.push_back(glm::translate(math::mat4(1.0f), position));
    }
    compiler.addInstancedObject("sky_stars", mesh, mat, std::move(instances), {}, false);
}

} // namespace

CompiledWorld synthesizeCompositionDomain(const WorldPlan& plan, const DomainDescriptor& domain,
                                           const ISpatialKeepoutField& keepout,
                                           core::TaskGraph* leafWorkers,
                                           surfaces::SurfaceBakeCache* cache) {
#if !defined(MGFX_HAS_PROC2B_BOTANY) || !MGFX_HAS_PROC2B_BOTANY
    if (plan.intent.botany > 0.0f && plan.intent.density > 0.0f)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "botanical capability is not compiled in");
#endif
    const auto limits = domainLimits(plan, domain);
    const SeedTree seed = SeedTree(plan.intent.seed).child(domain.id);
    // Forest canopy/terrain and its dependent garden must derive the same
    // stable ecological and candidate seeds across independently built domains.
    const SeedTree forestSeed = SeedTree(plan.intent.seed).child("forest-clearing-v1");
    DomainRealization realization = initialRealization(plan);
    bool geometryReduced = false;
    const bool hasPanels = domain.kind == DomainKind::Architecture &&
        plan.intent.preset != WorldPreset::Forest &&
        std::any_of(plan.layout.wallBays.begin(), plan.layout.wallBays.end(),
                    [](const PreparedWallBay& bay) { return bay.active; });
    for (;;) {
        try {
            std::optional<PreparedFlowMotif> flowMotif;
            if (domain.kind == DomainKind::FlowInserts) {
                if (plan.intent.preset != WorldPreset::FlowSanctuary && plan.intent.preset != WorldPreset::FlowBridge)
                    throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "flow inserts require a supported Flow room");
                SceneCompiler admission("successor/flow-inserts-admission", plan.intent.seed,
                                        limits.budget, limits.compiler);
                admission.checkMeshCapacity(kPreparedFlowMaxEdges * 20u, kPreparedFlowMaxEdges * 30u);
                // Reserve 12 MiB for source work and 8 MiB for the concurrently
                // live topology, relief buffers and fixed scratch. This is a
                // bounded planning envelope, not a measurement of process RSS.
                constexpr std::uint64_t consumerEnvelope = 8ull * 1024u * 1024u;
                constexpr std::uint64_t geometryBytes = kPreparedFlowMaxEdges * 20u * sizeof(scene::Vertex) +
                    kPreparedFlowMaxEdges * 30u * sizeof(std::uint32_t);
                if (3u * geometryBytes + 2ull * 1024u * 1024u > consumerEnvelope)
                    throw GenerationAdmissionError(AdmissionFailure::ScratchBudget, "flow sanctuary working envelope exceeded");
                flowMotif = prepareFlowMotif(plan.intent.seed);
            }
            const auto worldId = "successor/" + domain.id +
                (flowMotif ? (plan.intent.preset == WorldPreset::FlowBridge ? "/flow-bridge-v1/" : "/flow-sanctuary-v1/") + flowMotif->semanticSha256 : "");
            SceneCompiler compiler(worldId, plan.intent.seed, limits.budget, limits.compiler);
            switch (domain.kind) {
                case DomainKind::Court: court(compiler, plan, leafWorkers, cache); break;
                case DomainKind::Architecture:
                    if (plan.intent.preset == WorldPreset::Forest)
                        forestArchitecture(compiler, plan, keepout, forestSeed, realization);
                    else if (plan.intent.preset == WorldPreset::Hangar)
                        hangarArchitecture(compiler, plan, leafWorkers, cache, realization);
                    else architecture(compiler, plan, leafWorkers, cache, realization);
                    break;
                case DomainKind::Garden:
                    if (plan.intent.preset == WorldPreset::Forest)
                        forestGarden(compiler, plan, keepout, forestSeed, realization);
                    else garden(compiler, plan, seed, leafWorkers, cache, realization);
                    break;
                case DomainKind::Sky:
                    if (!plan.intent.starfield)
                        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "sky domain is disabled");
                    sky(compiler, plan, seed);
                    break;
                case DomainKind::FlowInserts:
                    flowInserts(compiler, plan, *flowMotif);
                    break;
                default: throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "unknown successor domain");
            }
            // Placement is certified by the coordinator, using actual geometry.
            auto world = compiler.finalize(nullptr);
            if (flowMotif) {
                world.scene.metadata["proc2B.flow_motif_sha256"] = flowMotif->semanticSha256;
                world.scene.metadata["proc2B.flow_motif_provenance"] = flowMotif->provenance;
                world.scene.metadata["proc2B.flow_source_work_units"] = std::to_string(flowMotif->stats.workUnits);
                world.scene.metadata["proc2B.flow_lowering_work_limit"] =
                    std::to_string(kPreparedFlowMaxWorkUnits - flowMotif->stats.workUnits - 1'000'000u);
                world.scene.metadata["proc2B.flow_extrusion_work_reserve"] = "1000000";
                world.scene.metadata["proc2B.flow_working_envelope_bytes"] = std::to_string(20ull * 1024u * 1024u);
            }
            world.realization = realization;
            return world;
        } catch (const GenerationAdmissionError& error) {
            if (realization.retryReasons.size() >= 3u) throw;
            bool reduced = false;
            const bool hasSecondaryGeometry = domain.kind == DomainKind::Garden ||
                (domain.kind == DomainKind::Architecture && plan.intent.preset == WorldPreset::Forest);
            const unsigned minPanelTileResolution =
                (plan.intent.preset == WorldPreset::MineralRiverSanctuary ||
                 plan.intent.preset == WorldPreset::ContemplativeSanctuary) ? 128u : 64u;
            if (error.reason == AdmissionFailure::GeometryBudget && hasSecondaryGeometry && !geometryReduced) {
                realization.secondaryRadialSegments = 4u;
                realization.maxChordError = std::max(realization.maxChordError, 0.06f);
                realization.secondaryLeafFraction = std::min(realization.secondaryLeafFraction, 0.45f);
                realization.degradationStep = std::max(realization.degradationStep, 1u);
                geometryReduced = reduced = true;
            } else if ((error.reason == AdmissionFailure::TextureBudget || error.reason == AdmissionFailure::ScratchBudget) &&
                       hasPanels && realization.patternTileResolution > minPanelTileResolution) {
                const auto next = std::max(minPanelTileResolution, realization.patternTileResolution / 2u);
                bool canReduce = true;
                if (error.reason == AdmissionFailure::ScratchBudget) {
                    // Verify the failing panel estimate and that the next size fits;
                    // do not hide an unrelated scratch failure with a retry.
                    surfaces::TextureBakeParams estimate{};
                    estimate.width = estimate.height = realization.patternTileResolution;
                    estimate.dimensionPolicy = surfaces::TextureDimensionPolicy::RequirePowerOfTwo;
                    estimate.samplesPerAxis = 2u;
                    estimate.bakeNormalAndOrm = !limits.budget.selectiveUnlitArchitecture;
                    estimate.seamlessWrap = false;
                    const std::uint64_t cap = limits.budget.tier == PerformanceTier::Low ? 32ull * 1024u * 1024u :
                        limits.budget.tier == PerformanceTier::Med ? 64ull * 1024u * 1024u : 128ull * 1024u * 1024u;
                    estimate.maxWorkingBytes = std::numeric_limits<std::uint64_t>::max();
                    const auto before = surfaces::estimateTextureBakeWorkingBytes(estimate);
                    estimate.width = estimate.height = next;
                    const auto after = surfaces::estimateTextureBakeWorkingBytes(estimate);
                    canReduce = before > cap && after <= cap;
                }
                if (canReduce) {
                    realization.patternTileResolution = next;
                    realization.degradationStep = std::max(realization.degradationStep, 2u);
                    reduced = true;
                }
            } else if ((error.reason == AdmissionFailure::GeometryBudget || error.reason == AdmissionFailure::InstanceBudget ||
                        error.reason == AdmissionFailure::ObjectBudget) && realization.microdetailEnabled &&
                       (domain.kind == DomainKind::Garden || domain.kind == DomainKind::Architecture)) {
                realization.microdetailEnabled = false;
                realization.degradationStep = 3u;
                reduced = true;
            }
            if (!reduced) throw;
            realization.retryReasons.push_back(error.reason);
        }
    }
}

} // namespace mgfx::procedural2B::worlds
