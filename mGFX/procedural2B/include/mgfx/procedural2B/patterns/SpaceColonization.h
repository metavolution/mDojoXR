#pragma once

// 2D & 3D Space Colonization Algorithm (`SpaceColonization`) for `mgfx::procedural2B`.
//
// Synthesizes natural branching structures (bonsai crowns, forest canopy trees,
// creeping boulder roots, ornamental botanical wall reliefs, and vascular energy
// conduits) into the unified `math2B::PatternGraph` IR with Strahler orders and
// Murray's Law radii.

#include <cstdint>
#include <functional>
#include <vector>

#include "mgfx/math/Types.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/math/PatternGraph.h"

namespace mgfx::procedural2B::patterns {

enum class ColonizationNeighborSearch : std::uint8_t {
    Reference,
    SpatialGrid,
};

struct SpaceColonizationParams {
    // Attractor envelope (supports 3D crown ellipsoid/box or 2D planar region when
    // minBounds.z == maxBounds.z or flattenTo2D == true):
    math::vec3 attractorMin{-1.0f, 0.4f, -1.0f};
    math::vec3 attractorMax{ 1.0f, 2.2f,  1.0f};
    bool ellipsoidalCrown = true;
    bool flattenTo2D = false;

    // Candidate attractors generated before prefix-stable `activeFraction` filtering:
    std::uint32_t maxAttractors = 360u;
    float activeFraction = 1.0f;

    // Growth kinematics:
    float influenceRadius = 0.65f;
    float killRadius = 0.14f;
    float stepLength = 0.09f;
    std::uint32_t maxIterations = 96u;
    std::uint32_t maxNodes = 1200u;

    // Biological tropisms:
    math::vec3 tropismDirection{0.0f, 1.0f, 0.0f};
    float tropismWeight = 0.18f;
    float curlJitterWeight = 0.08f;

    // Vascular / structural radius scaling (Murray's Law):
    float tipRadius = 0.012f;
    float murrayExponent = 2.49f;
    float maxRootRadius = 0.22f;

    // Root seed positions + initial growth directions:
    std::vector<math::vec3> rootPositions{{0.0f, 0.0f, 0.0f}};
    math::vec3 initialTrunkDirection{0.0f, 1.0f, 0.0f};
    std::uint32_t trunkPreSteps = 4u;

    // Optional surface-hugging projection callback (e.g. projects creeping roots
    // onto boulder SDFs or wall panels):
    std::function<math::vec3(const math::vec3&)> surfaceConstraint{};

    // Opt-in acceleration. The bounded grid falls back to the reference scan
    // for extreme coordinates, dense cells or large node limits. Growth and
    // morphology parameters are unchanged; density filtering is not a stable
    // substitute for a separately authored canonical morphology.
    ColonizationNeighborSearch neighborSearch = ColonizationNeighborSearch::Reference;
    bool strictForestTopology = false;
};

[[nodiscard]] math2B::PatternGraph generateSpaceColonization(
    const SpaceColonizationParams& params,
    const SeedTree& seed);

} // namespace mgfx::procedural2B::patterns
