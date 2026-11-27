#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <utility>
#include <vector>

#include "mgfx/math/Bounds.h"

namespace mgfx::scene {

/// Shared static-scene optimization policy for direct forward and Quest XR paths.
/// Encodes the validated Wave-A/Wave-B spatial zoning, Rigid32/Affine64 packing,
/// 2D_ARRAY material coalescing, and chunk-replay thresholds in one place.
struct SceneOptimizationPolicy {
    bool preferStaticChunkReplay = true;
    bool preferCompactRigidVertices = true;
    bool preferDomainArrayCoalescing = true;
    float staticBatchRadiusScale = 3.0f;
    float minChunkReplayRadius = 3.5f;
    float maxCoalescedBatchRadius = 5.5f;

    [[nodiscard]] static constexpr SceneOptimizationPolicy spatialDirectDefault() noexcept {
        return SceneOptimizationPolicy{};
    }

    [[nodiscard]] static constexpr SceneOptimizationPolicy compactDirectDefault() noexcept {
        SceneOptimizationPolicy p{};
        p.preferStaticChunkReplay = false;
        p.preferCompactRigidVertices = true;
        p.preferDomainArrayCoalescing = true;
        p.staticBatchRadiusScale = 16.0f;
        p.minChunkReplayRadius = 0.0f;
        p.maxCoalescedBatchRadius = 0.0f;
        return p;
    }

    template <typename SceneLike>
    static void applyTo(
        SceneLike& scene,
        const SceneOptimizationPolicy& policy = spatialDirectDefault()) noexcept {
        scene.preferStaticChunkReplay = policy.preferStaticChunkReplay;
        scene.preferCompactRigidVertices = policy.preferCompactRigidVertices;
        scene.preferDomainArrayCoalescing = policy.preferDomainArrayCoalescing;
        scene.staticBatchRadiusScale = policy.staticBatchRadiusScale;
        if constexpr (requires { scene.minChunkReplayRadius = 0.0f; }) {
            scene.minChunkReplayRadius = policy.minChunkReplayRadius;
        }
        if constexpr (requires { scene.maxCoalescedBatchRadius = 0.0f; }) {
            scene.maxCoalescedBatchRadius = policy.maxCoalescedBatchRadius;
        }
    }
};

/// Drops fine triangle-chunk replay bounds on small static batches whose outer
/// bound is smaller than minChunkBatchRadius, keeping coarse single-draw replay
/// instead of emitting many sub-batch draws per eye.
template <typename Batch>
inline std::size_t pruneSmallStaticChunkBatches(
    std::vector<Batch>& staticOpaqueBatches,
    float minChunkBatchRadius = 3.5f) noexcept {
    if (!std::isfinite(minChunkBatchRadius) || minChunkBatchRadius <= 0.0f) {
        return 0;
    }
    std::size_t pruned = 0;
    for (auto& batch : staticOpaqueBatches) {
        if (!batch.chunkBounds.empty() &&
            (!std::isfinite(batch.bounds.radius) || batch.bounds.radius < minChunkBatchRadius)) {
            batch.chunkBounds.clear();
            ++pruned;
        }
    }
    return pruned;
}

/// Coalesces adjacent static batches that share mesh, material (and 2D_ARRAY
/// binding), instance buffer layout/offset, render flags, visibility, and a
/// contiguous [firstInstance, firstInstance + instanceCount) range when their
/// merged bounding sphere radius stays within maxMergedRadius.
template <typename Batch>
inline std::size_t coalesceContiguousStaticBatches(
    std::vector<Batch>& staticOpaqueBatches,
    float maxMergedRadius = 5.5f,
    bool coalesceWindBatches = false) {
    if (staticOpaqueBatches.size() < 2u || std::isnan(maxMergedRadius) ||
        maxMergedRadius <= 0.0f) {
        return 0;
    }

    const auto sameVisibility = [](const Batch& lhs, const Batch& rhs) noexcept {
        if constexpr (requires { lhs.visibility; rhs.visibility; }) {
            return lhs.visibility == rhs.visibility;
        }
        return true;
    };
    const auto sameDomainArray = [](const Batch& lhs, const Batch& rhs) noexcept {
        if constexpr (requires { lhs.domainArrayMaterialIndex; rhs.domainArrayMaterialIndex; }) {
            return lhs.domainArrayMaterialIndex == rhs.domainArrayMaterialIndex;
        }
        return true;
    };
    const auto sameInstanceSegment = [](const Batch& lhs, const Batch& rhs) noexcept {
        if constexpr (requires { lhs.instanceByteOffset; rhs.instanceByteOffset; }) {
            if (lhs.instanceByteOffset != rhs.instanceByteOffset) return false;
        }
        if constexpr (requires { lhs.affine64; rhs.affine64; }) {
            if (lhs.affine64 != rhs.affine64) return false;
        }
        return true;
    };

    const std::size_t originalCount = staticOpaqueBatches.size();
    std::vector<Batch> compacted;
    compacted.reserve(originalCount);

    for (auto& batch : staticOpaqueBatches) {
        if (batch.instanceCount == 0u) {
            continue;
        }
        if (!compacted.empty()) {
            Batch& prev = compacted.back();
            constexpr std::uint32_t kMaxCount = std::numeric_limits<std::uint32_t>::max();
            const bool contiguousInstances =
                prev.instanceCount <= kMaxCount - prev.firstInstance &&
                batch.instanceCount <= kMaxCount - prev.instanceCount &&
                prev.firstInstance + prev.instanceCount == batch.firstInstance;
            const bool windCompatible = coalesceWindBatches
                ? (prev.windSway == batch.windSway)
                : (!prev.windSway && !batch.windSway);
            if (prev.chunkBounds.empty() && batch.chunkBounds.empty() &&
                prev.meshIndex == batch.meshIndex &&
                prev.materialIndex == batch.materialIndex &&
                sameDomainArray(prev, batch) &&
                sameInstanceSegment(prev, batch) &&
                windCompatible &&
                prev.castShadows == batch.castShadows &&
                sameVisibility(prev, batch) &&
                contiguousInstances) {
                const math::BoundingSphere merged =
                    math::mergeBoundingSpheres(prev.bounds, batch.bounds);
                if (std::isfinite(merged.center.x) && std::isfinite(merged.center.y) &&
                    std::isfinite(merged.center.z) && std::isfinite(merged.radius) &&
                    merged.radius <= maxMergedRadius) {
                    prev.instanceCount += batch.instanceCount;
                    prev.bounds = merged;
                    continue;
                }
            }
        }
        compacted.push_back(std::move(batch));
    }

    if (compacted.size() < originalCount) {
        staticOpaqueBatches = std::move(compacted);
        return originalCount - staticOpaqueBatches.size();
    }
    return 0;
}

/// Applies compact-rigid / 2D_ARRAY / spatial-zoning defaults across all slices
/// of a Procedural 2B replay partition before GPU adoption.
template <typename PartitionLike>
inline void applySpatialOptimizationToPartition(
    PartitionLike& partition,
    bool allowSpatialTuning,
    const SceneOptimizationPolicy& policy =
        SceneOptimizationPolicy::spatialDirectDefault()) noexcept {
    partition.staticScene.preferCompactRigidVertices = policy.preferCompactRigidVertices;
    partition.staticScene.preferDomainArrayCoalescing = policy.preferDomainArrayCoalescing;
    partition.dynamicScene.preferCompactRigidVertices = policy.preferCompactRigidVertices;
    partition.dynamicScene.preferDomainArrayCoalescing = policy.preferDomainArrayCoalescing;
    for (auto& group : partition.livingGroups) {
        group.scene.preferCompactRigidVertices = policy.preferCompactRigidVertices;
        group.scene.preferDomainArrayCoalescing = policy.preferDomainArrayCoalescing;
    }
    if (allowSpatialTuning) {
        policy.applyTo(partition.staticScene, policy);
        partition.dynamicScene.staticBatchRadiusScale = policy.staticBatchRadiusScale;
    }
}

/// Enforces a replay-item budget on an adopted static SceneHandle by first
/// dropping small chunk bounds and coalescing within `policy.maxCoalescedBatchRadius`,
/// then greedily shedding remaining fine chunk bounds smallest-radius first.
template <typename SceneHandleLike, typename CountReplayItemsFn>
inline void applySpatialStaticReplayBudget(
    SceneHandleLike& handle,
    std::size_t baseReplayItems,
    std::size_t reserveReplayItems,
    std::size_t maxReplayItems,
    CountReplayItemsFn&& countReplayItems,
    const SceneOptimizationPolicy& policy =
        SceneOptimizationPolicy::spatialDirectDefault()) {
    (void)pruneSmallStaticChunkBatches(
        handle.staticOpaqueBatches, policy.minChunkReplayRadius);
    (void)coalesceContiguousStaticBatches(
        handle.staticOpaqueBatches, policy.maxCoalescedBatchRadius);
    while (baseReplayItems + countReplayItems(handle) + reserveReplayItems >
           maxReplayItems) {
        std::size_t bestIdx = handle.staticOpaqueBatches.size();
        float smallestRadius = std::numeric_limits<float>::infinity();
        for (std::size_t b = 0; b < handle.staticOpaqueBatches.size(); ++b) {
            const auto& candidate = handle.staticOpaqueBatches[b];
            if (candidate.chunkBounds.size() <= 1u) continue;
            const float r =
                std::isfinite(candidate.bounds.radius) ? candidate.bounds.radius : 0.0f;
            if (bestIdx == handle.staticOpaqueBatches.size() || r < smallestRadius) {
                bestIdx = b;
                smallestRadius = r;
            }
        }
        if (bestIdx == handle.staticOpaqueBatches.size()) {
            (void)coalesceContiguousStaticBatches(
                handle.staticOpaqueBatches, std::numeric_limits<float>::infinity());
            break;
        }
        handle.staticOpaqueBatches[bestIdx].chunkBounds.clear();
        (void)coalesceContiguousStaticBatches(
            handle.staticOpaqueBatches, policy.maxCoalescedBatchRadius);
    }
}

} // namespace mgfx::scene
