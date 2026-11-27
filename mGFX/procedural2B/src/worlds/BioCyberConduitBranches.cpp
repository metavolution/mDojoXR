#include "BioCyberConduitBranches.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "mgfx/procedural2B/geometry/TubeSweeper.h"
#include "mgfx/procedural2B/patterns/SpaceColonization.h"
#include "mgfx/procedural2B/surfaces/SculpturalLightBaker.h"

namespace mgfx::procedural2B::worlds {

void emitBioCyberConduitBranches(SceneCompiler& compiler, const WorldPlan& plan,
                                 scene::MaterialIndex material,
                                 const LivingPhaseChannel& /* channel */) {
    if (plan.intent.preset != WorldPreset::BioCyber || plan.intent.circuitry <= 0.0f ||
        plan.intent.emissiveActivity <= 0.0f) return;

    // Choose the same semantic anchor before density filtering. A change of
    // density can add the graph but cannot relocate an existing one.
    const PreparedWallBay* anchor = nullptr;
    for (const auto& bay : plan.layout.wallBays) {
        if (!bay.enabled || bay.motif != 1u) continue;
        if (!anchor || bay.activationRank < anchor->activationRank ||
            (bay.activationRank == anchor->activationRank && bay.id < anchor->id)) anchor = &bay;
    }
    if (!anchor || !anchor->active) return;

    patterns::SpaceColonizationParams growth{};
    growth.attractorMin = {-0.65f, 0.24f, 0.0f};
    growth.attractorMax = { 0.65f, 1.60f, 0.0f};
    growth.ellipsoidalCrown = false;
    growth.flattenTo2D = true;
    growth.maxAttractors = 32u + 16u * plan.intent.morphologyComplexity;
    if (growth.maxAttractors > compiler.budget().maxSpaceColonizationAttractors)
        throw GenerationAdmissionError(AdmissionFailure::GeometryBudget,
                                       "BioCyber conduit attractor allowance exceeded");
    growth.activeFraction = 1.0f;
    growth.influenceRadius = 0.80f;
    growth.killRadius = 0.13f;
    growth.stepLength = 0.11f;
    growth.maxIterations = 48u;
    growth.maxNodes = 36u + 16u * plan.intent.morphologyComplexity;
    growth.tropismWeight = 0.10f + 0.16f * plan.intent.organicCurvature;
    growth.curlJitterWeight = 0.02f + 0.12f * plan.intent.organicCurvature;
    growth.tipRadius = 0.009f;
    growth.maxRootRadius = 0.026f;
    growth.murrayExponent = 2.0f;
    growth.rootPositions = {{0.0f, 0.0f, 0.0f}};
    growth.trunkPreSteps = 3u;
    growth.strictForestTopology = true;
    const auto seed = SeedTree(plan.intent.seed).indexed("biocyber-vascular-wall-v1", anchor->id);
    auto graph = patterns::generateSpaceColonization(growth, seed);
    if (graph.edges.empty()) return;

    // Fit the entire graph inside the prepared wall frame, with margins for
    // spline interpolation, tube radius and the bay's structural frame.
    const auto bounds = graph.computeBounds3D();
    const float width = std::max(bounds.max.x - bounds.min.x, 0.001f);
    const float height = std::max(bounds.max.y - bounds.min.y, 0.001f);
    const auto& frame = anchor->attachment;
    const float scale = std::min({1.0f, frame.halfExtent.x * 0.70f / width,
                                  frame.halfExtent.y * 0.58f / height});
    const float centerX = 0.5f * (bounds.min.x + bounds.max.x);
    const auto base = frame.origin - frame.axisV * (frame.halfExtent.y * 0.38f) +
                      frame.normal * 0.10f;
    for (auto& node : graph.nodes) {
        const auto local = node.position;
        node.position = base + frame.axisU * ((local.x - centerX) * scale) +
                        frame.axisV * ((local.y - bounds.min.y) * scale);
    }
    const auto solved = graph.solveForestTopologyAndMurrayRadii(
        math2B::PatternTopologyKind::RootedForest, growth.tipRadius,
        growth.murrayExponent, growth.maxRootRadius, growth.maxNodes, growth.maxNodes);
    if (!solved.valid())
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "BioCyber conduit graph topology rejected");

    geometry::TubeSweepParams sweep{};
    sweep.name = "biocyber_vascular_conduit";
    sweep.radialSegments = 5u;
    sweep.splineSubdivisions = 1u;
    sweep.stampNormalizedArcLengthInUvY = false;
    sweep.admissionCompiler = &compiler;
    auto mesh = geometry::sweepPatternGraph(graph, sweep);
    if (mesh.indices.empty()) return;
    surfaces::bakeSculpturalVertexLighting(mesh, plan.layout.lightRig, compiler.budget().tier,
                                           SemanticMaterialRole::LivingLuminaire);
    const auto meshIndex = compiler.addMesh(std::move(mesh), false, false);
    compiler.addObject("biocyber_vascular_conduit", meshIndex, material);
}

} // namespace mgfx::procedural2B::worlds
