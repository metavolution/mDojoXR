#pragma once

// Static Mesh Batch Combiner & Spatial GPU Instance Packer (`InstancingPacker`)
// for `mgfx::procedural2B`.
//
// Keeps Quest 3 (`Med`) and Desktop (`High`) CPU draw submissions minimal while
// preserving frustum/LRZ culling granularity:
//   1. `appendMeshTransformed`: merges sub-elements of the same material (e.g.
//      modular bay timber frames, bonsai foliage pads, ceiling coffers) into a
//      single static `scene::MeshData` (subsequently split into `MeshChunk`s by
//      `SceneCompiler::addMesh`).
//   2. `SpatialInstancePacker`: collects repeated instances (bamboo culms,
//      leaves, blossoms, lanterns, stars) and emits spatially-zoned GPU instance
//      batches into `SceneCompiler::addInstancedObject`.

#include <cstdint>
#include <string>
#include <vector>

#include "mgfx/math/Types.h"
#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/scene/Scene.h"

namespace mgfx::procedural2B::geometry {

enum class InstanceOrdering : std::uint8_t {
    Auto,
    Legacy,
    Canonical,
};

void appendMeshTransformed(
    scene::MeshData& dst,
    const scene::MeshData& src,
    const math::mat4& transform = math::mat4(1.0f),
    const math::vec4& colorTint = math::vec4(1.0f));

class SpatialInstancePacker {
public:
    void clear() noexcept;

    void addInstance(const math::mat4& transform,
                     const math::vec4& colorTint = math::vec4(1.0f));

    [[nodiscard]] std::size_t size() const noexcept { return m_transforms.size(); }
    [[nodiscard]] bool empty() const noexcept { return m_transforms.empty(); }

    // Partitions collected instances into spatial XZ grid cells of width
    // `zoneCellMeters` (or a single batch when `zoneCellMeters <= 0`) and
    // registers each non-empty zone via `SceneCompiler::addInstancedObject`.
    std::uint32_t emitIntoCompiler(
        SceneCompiler& compiler,
        const std::string& baseName,
        scene::MeshIndex mesh,
        scene::MaterialIndex material,
        float zoneCellMeters = 8.0f,
        bool castShadows = true,
        bool windSway = false,
        InstanceOrdering ordering = InstanceOrdering::Auto) const;

private:
    std::vector<math::mat4> m_transforms;
    std::vector<math::vec4> m_tints;
};

} // namespace mgfx::procedural2B::geometry
