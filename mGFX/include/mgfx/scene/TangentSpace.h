#pragma once

// Authoring-grade tangent-space preparation for CPU Scene geometry.
//
// This boundary is intentionally separate from GeometryProcessing's lightweight
// render-safety repair. MikkTSpace returns a tangent per face corner; preserving
// that result may require splitting an indexed source vertex at mirrored/seamed
// UV boundaries. Callers therefore run this only on a private candidate Scene
// before GPU adoption, never on live renderer resources.

#include <cstddef>
#include <limits>
#include <string>

#include "mgfx/scene/Scene.h"

namespace mgfx::scene {

struct MikkTangentPreparationReport {
    bool success = false;
    std::size_t triangleCount = 0;
    std::size_t generatedCorners = 0;
    // Corners where MikkTSpace's angle-weighted average came out empty
    // (sliver / UV-collapsed face, or shading normal perpendicular to the
    // face). They receive the per-face Gram-Schmidt frame instead.
    std::size_t fallbackCorners = 0;
    // Subset of fallbackCorners with no derivable direction (deterministic
    // perpendicular to the normal). Bounded by maxArbitraryCornerFraction.
    std::size_t arbitraryCorners = 0;
    std::size_t sourceVertices = 0;
    std::size_t outputVertices = 0;
    std::size_t splitVertices = 0;
    std::string diagnostic;
};

struct MikkTangentPreparationLimits {
    // Maximum vertices that may be appended when one indexed source vertex
    // needs distinct per-corner tangent frames. The source vertex array itself
    // is not counted. A caller can therefore turn a quality/content ceiling
    // into an allocation guard instead of discovering an oversized candidate
    // only after generation has completed.
    std::size_t maxAdditionalVertices =
        std::numeric_limits<std::size_t>::max();
    // Maximum share of face corners whose fallback frame carries no surface
    // information at all (sliver / collapsed-UV face, or face tangent parallel
    // to the normal). Healthy meshes sit far below 1%; above it UV0/normals do
    // not describe the surface and preparation is rejected (fail-closed)
    // rather than shading garbage.
    double maxArbitraryCornerFraction = 0.01;
};

// Generate MikkTSpace-compatible tangents for one indexed triangle mesh.
//
// Requirements:
//   * complete triangle index list;
//   * finite positions, normals, and UV0 on every referenced vertex;
//   * non-zero referenced normals;
//   * at least one non-degenerate geometric + UV triangle.
//
// The operation is transactional: `mesh` is modified only after MikkTSpace has
// returned a complete tangent for every face corner and the re-indexed result is
// fully constructed. Existing chunks remain valid because triangle order and
// positions are unchanged; only vertex identity may split at tangent seams.
[[nodiscard]] MikkTangentPreparationReport prepareMikkTangents(
    MeshData& mesh,
    const MikkTangentPreparationLimits& limits = {});

}  // namespace mgfx::scene
