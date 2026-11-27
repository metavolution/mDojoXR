#pragma once

#include <cstdint>
#include <vector>

#include "mgfx/scene/Scene.h"

namespace mgfx::scene {

struct StaticMeshPartitionLimits {
    std::uint32_t trianglesPerChunk = 1024;
    std::uint32_t maxTriangles = 1'000'000;
    std::uint32_t maxChunks = 1024;
};

// A private cold derivative, not a mutation of imported/cache-owned geometry.
// Only index order changes. Vertex bytes, triangle winding and material ownership
// remain with the caller. The ordinal map refers to the input triangle order.
struct StaticMeshPartition {
    std::vector<std::uint32_t> indices;
    std::vector<MeshChunk> chunks;
    std::vector<std::uint32_t> sourceTriangleOrdinals;
};

// Caller must establish static opaque, order-independent draw semantics first.
// Deterministic balanced centroid splits produce exactly ceil(T / leafBudget)
// leaves. Bounds enclose all three vertices of every triangle in a leaf.
// Invalid geometry/limits or unrepresentable bounds throw invalid_argument;
// allocation errors propagate. Source and its existing chunks remain untouched.
[[nodiscard]] StaticMeshPartition partitionStaticMesh(
    const MeshData& source, StaticMeshPartitionLimits limits = {});

} // namespace mgfx::scene
