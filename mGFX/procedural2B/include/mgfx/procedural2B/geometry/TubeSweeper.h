#pragma once

// L2 Bishop-Frame Variable-Radius 3D Tube, Branch, Root, Bamboo & Conduit
// Sweeper (`TubeSweeper`) for `mgfx::procedural2B`.

#include <cstddef>
#include <cstdint>
#include <string>

#include "mgfx/math/Types.h"
#include "mgfx/procedural2B/math/ParallelTransportSpline.h"
#include "mgfx/procedural2B/math/PatternGraph.h"
#include "mgfx/scene/Scene.h"

namespace mgfx::procedural2B { class SceneCompiler; }

namespace mgfx::procedural2B::geometry {

struct TubeSweepParams {
    std::string name = "swept_tube";
    std::uint32_t radialSegments = 10u;
    std::uint32_t splineSubdivisions = 4u;
    float maxChordError = 0.0f; // opt-in centerline deviation in local meters
    std::size_t maxAdaptiveSamples = 4096;
    float radiusScale = 1.0f;
    float minRadius = 0.002f;

    // Optional organic root-buttress fluting near s_hat == 0:
    float rootFlareScale = 0.0f;     // e.g. 0.45 adds +45% flared base
    float rootFlareFalloff = 5.0f;
    std::uint32_t fluteLobeCount = 0u;
    float fluteAmplitude = 0.0f;

    // Optional bamboo nodal rings along arc-length:
    float bambooInternodeLength = 0.0f; // > 0 enables raised bamboo culm nodes
    float bambooNodeRidgeScale = 0.14f;
    // Opt in to inserting node-center and paired profile-shoulder rings on the
    // sampled centerline. The limit bounds both temporary frames and mesh.
    // Default false preserves the legacy ring sequence.
    bool sampleBambooNodes = false;
    std::size_t maxAxialSamples = 4096;

    // UV mapping:
    float uvCircumferenceRepeats = 1.0f;
    float uvLengthPerMeter = 1.0f;
    bool stampNormalizedArcLengthInUvY = false; // true for L3 soliton conduits/veins!

    bool capStart = true;
    bool capEnd = true;
    math::vec4 baseVertexColor{1.0f};

    // Optional borrowed compiler for pre-allocation admission. The compiler
    // must outlive each sweep; it rechecks when the completed mesh is added.
    // Strict sweeps also admit mesh vector capacities and requested reserve
    // overlap against the remaining geometry bytes. Spline/topology scratch,
    // allocator overhead and implementation-specific reserve over-allocation
    // are outside that pre-allocation bound. Actual capacity is checked after
    // reserve. Rejection can leave spare capacity in dst, but emits no vertices
    // or indices for that append. addMesh still charges logical geometry only.
    const SceneCompiler* admissionCompiler = nullptr;

    // Used by sweepPatternGraph when constructing a spline; it does not
    // reinterpret the prebuilt spline passed to appendSweptSpline or
    // sweepSplineTube. Fixed subdivisions keep smoothstep radius interpolation;
    // adaptive polyline sampling is not supported. Catmull-Rom is the default.
    math2B::SplineCenterlineMode centerlineMode = math2B::SplineCenterlineMode::CatmullRom;
};

// Sweeps a single `ParallelTransportSpline` into `dst` (appending to existing geometry).
void appendSweptSpline(
    scene::MeshData& dst,
    const math2B::ParallelTransportSpline& spline,
    const TubeSweepParams& params,
    float normalizedArcStart = 0.0f,
    float normalizedArcEnd = 1.0f);

[[nodiscard]] scene::MeshData sweepSplineTube(
    const math2B::ParallelTransportSpline& spline,
    const TubeSweepParams& params);

// Sweeps all trunk-to-tip chains and anastomosis bridges of a `PatternGraph`
// into a single unified 3D `scene::MeshData`.
// Junction policy: secondary chains begin at their parent center with an open
// embedded root; bridge ends are likewise embedded. Primary roots/tips use the
// requested caps. Tubes overlap at junctions: this is a visual union, not a
// welded manifold or a transport simulation. Placement must inspect all tubes.
[[nodiscard]] scene::MeshData sweepPatternGraph(
    const math2B::PatternGraph& graph,
    const TubeSweepParams& params);

} // namespace mgfx::procedural2B::geometry
