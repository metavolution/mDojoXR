#pragma once

// Cold CPU mesh simplification for generated level-of-detail chains.
//
// Layer: scene (CPU only, no Vulkan). Producers call this once outside frame
// recording; the renderer only ever sees ordinary retained vk::Mesh levels.
//
// Algorithm: quadric-error-metric half-edge collapse onto an EXISTING vertex.
// Output indices reference the caller's original vertex array, so no vertex
// attribute is ever interpolated or invented (UVs, tangents, skin weights and
// colors stay exact). Vertices that share a bit-identical position ("wedges",
// i.e. UV/normal seams) move together: a collapse is accepted only if every
// live wedge of the source position has a connected partner wedge on the
// target position, so seams slide along themselves instead of tearing.
//
// Collapse ORDER uses area-weighted quadrics. The reported/capped ERROR uses a
// unit-weight quadric: sqrt(sum of squared distances to every merged source
// plane) >= the largest such plane distance, relative to the source bounding
// radius. Conservative and cheap; useful for projected-error transitions, but
// not a certified Hausdorff bound (it measures planes, not surface patches).

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace mgfx::scene {

struct MeshSimplifyOptions {
    // Stop once live triangles <= ceil(targetTriangleRatio * source triangles).
    float targetTriangleRatio = 0.5f;
    // Reject any single collapse whose error exceeds this fraction of the
    // source bounding radius. Generation stops early rather than exceed it.
    float maxRelativeError = 0.02f;
    // true: open-boundary positions never move. false: boundary positions may
    // only slide along boundary edges (boundary quadrics keep the silhouette).
    bool lockBorders = false;
};

struct MeshSimplifyResult {
    std::vector<std::uint32_t> indices;   // Triangle list into the source vertices.
    float relativeError = 0.0f;           // Max accepted collapse error / radius.
    std::uint32_t sourceTriangles = 0;
    std::uint32_t triangles = 0;
};

// positions: first float of the first vertex position (x,y,z consecutive),
// positionStrideBytes: distance between vertices (e.g. sizeof(vk::Vertex)).
// Throws std::invalid_argument on non-triangle index counts, out-of-range
// indices, non-finite positions or invalid options. Degenerate source
// triangles (two corners on one position) are dropped from the output.
[[nodiscard]] MeshSimplifyResult simplifyMeshIndices(
    const float* positions, std::size_t vertexCount, std::size_t positionStrideBytes,
    std::span<const std::uint32_t> indices, const MeshSimplifyOptions& options);

// Rewrites `indices` in place to a dense vertex range [0, N) in first-use
// order and returns, for each new vertex, its old vertex index. Used to give
// coarse levels their own compact vertex buffers. Throws on out-of-range.
[[nodiscard]] std::vector<std::uint32_t> compactIndexedVertices(
    std::span<std::uint32_t> indices, std::size_t vertexCount);

} // namespace mgfx::scene
