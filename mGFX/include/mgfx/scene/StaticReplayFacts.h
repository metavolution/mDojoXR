#pragma once

#include <cmath>
#include <cstdint>
#include <limits>

#include "mgfx/scene/SceneHandle.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Instance.h"

namespace mgfx::scene {

// Cold retained-adoption census, not per-eye visibility or issued draw counts.
// Default/uninspected owners have no proof; an inspected empty table is known0.
struct StaticReplayFacts {
    bool known = false;
    std::uint64_t staticBatchCount = 0;
    std::uint64_t chunkReplayBatchCount = 0;
    std::uint64_t replayChunkCount = 0;
    std::uint64_t coarseBatchCount = 0;
};

// Inspect only an owner whose adoption has completed. No native calls,
// allocations, mutation or stored borrows. Any malformed batch invalidates the
// whole observation rather than silently undercounting the skipped geometry.
[[nodiscard]] inline StaticReplayFacts inspectStaticReplay(const SceneHandle& handle) noexcept {
    StaticReplayFacts facts;
    facts.known = true;
    if (handle.staticOpaqueBatches.empty()) return facts;

    const auto* instances = handle.staticInstanceBuffer.get();
    if (!instances || instances->handle() == VK_NULL_HANDLE) return {};
    const auto instanceCapacity = instances->size() / sizeof(vk::InstanceData);
    constexpr auto maxCount = std::numeric_limits<std::uint64_t>::max();

    for (const auto& batch : handle.staticOpaqueBatches) {
        if (batch.meshIndex >= handle.meshes.size() ||
            batch.materialIndex >= handle.materials.size() ||
            !handle.meshes[batch.meshIndex] || batch.instanceCount == 0 ||
            batch.instanceCount - 1 >
                std::numeric_limits<std::uint32_t>::max() - batch.firstInstance ||
            batch.firstInstance > instanceCapacity ||
            batch.instanceCount > instanceCapacity - batch.firstInstance) return {};

        const auto& mesh = *handle.meshes[batch.meshIndex];
        if (mesh.vertexBuffer() == VK_NULL_HANDLE || mesh.indexBuffer() == VK_NULL_HANDLE ||
            mesh.indexCount() == 0) return {};

        const auto chunkCount = batch.chunkBounds.size();
        if (chunkCount != 0) {
            if (chunkCount != mesh.chunks().size() ||
                !mesh.hasCompleteTriangleChunkPartition()) return {};
            // Match DrawQueue's chunk admission, including valid point bounds.
            // Coarse aggregate bounds may be untrusted: replay still draws them
            // with conservative culling bypass, so do not reject those here.
            for (const auto& bound : batch.chunkBounds) {
                if (!std::isfinite(bound.center.x) || !std::isfinite(bound.center.y) ||
                    !std::isfinite(bound.center.z) || !std::isfinite(bound.radius) ||
                    bound.radius < 0.0f) return {};
            }
        }

        if (facts.staticBatchCount == maxCount ||
            chunkCount > maxCount - facts.replayChunkCount) return {};
        ++facts.staticBatchCount;
        if (chunkCount == 0) {
            ++facts.coarseBatchCount;
        } else {
            ++facts.chunkReplayBatchCount;
            facts.replayChunkCount += static_cast<std::uint64_t>(chunkCount);
        }
        // The two disjoint batch counters sum to staticBatchCount; its guard
        // also bounds both increments. Chunk sums need their separate guard.
    }
    return facts;
}

} // namespace mgfx::scene
