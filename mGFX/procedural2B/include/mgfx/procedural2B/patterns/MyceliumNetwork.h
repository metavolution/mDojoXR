#pragma once

// Loop-Forming Chemotactic Hyphal Growth (`MyceliumNetwork`) for `mgfx::procedural2B`.
//
// Models fungal mycelium & bioluminescent root/energy meshes:
//   - Multi-spore inoculum roots
//   - Chemotaxis toward nutrient hotspots + divergence-free `curlNoise2D` meandering
//   - Stochastic dichotomous tip branching
//   - Characteristic **anastomosis** (hyphal fusion): when an active growing tip
//     approaches an existing non-ancestor hypha within `anastomosisRadius`, it
//     fuses into a closed transport loop (`PatternEdge::isAnastomosisBridge = true`)!

#include <cstdint>
#include <vector>

#include "mgfx/math/Types.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/math/PatternGraph.h"

namespace mgfx::procedural2B::patterns {

struct MyceliumNetworkParams {
    math::vec2 domainMin{-1.0f, -1.0f};
    math::vec2 domainMax{ 1.0f,  1.0f};
    bool embedOnXZPlane = false; // false -> XY (z=planeCoord), true -> XZ (y=planeCoord)
    float planeCoord = 0.0f;

    std::uint32_t sporeRootCount = 4u;
    std::uint32_t initialTipsPerSpore = 5u;
    std::uint32_t nutrientHotspotCount = 14u;
    float activeFraction = 1.0f;

    float stepLength = 0.045f;
    std::uint32_t maxSteps = 55u;
    std::uint32_t maxNodes = 1400u;

    float branchProbability = 0.14f;
    float branchHalfAngleRadians = 0.48f;
    float chemotaxisWeight = 0.42f;
    float curlMeanderWeight = 0.52f;
    float curlFrequency = 2.4f;

    // Hyphal loop fusion (anastomosis):
    float anastomosisRadius = 0.075f;
    std::uint32_t minTopologicalSeparationForFusion = 5u;

    // Murray's Law biological fluid scaling (alpha ~ 3.0):
    float tipRadius = 0.005f;
    float murrayExponent = 3.0f;
    float maxRootRadius = 0.032f;
    bool strictForestTopology = false;
    math2B::PatternGraphUnits graphUnits = math2B::PatternGraphUnits::Meters;
};

[[nodiscard]] math2B::PatternGraph generateMyceliumNetwork(
    const MyceliumNetworkParams& params,
    const SeedTree& seed);

} // namespace mgfx::procedural2B::patterns
