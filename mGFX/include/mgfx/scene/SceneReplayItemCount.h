#pragma once

// Cold inspection of an adopted handle before a candidate is published.
// Counts pre-cull queue items, not per-eye/pass GPU commands or visible draws.
// Hosts retain resource ownership and decide their own aggregate budget.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>

#include "mgfx/scene/InstanceData.h"
#include "mgfx/scene/SceneReplayAccess.h"
#include "mgfx/scene/SceneReplayCost.h"

namespace mgfx::scene {

namespace detail {

inline void addSceneReplayItems(std::size_t& total, std::size_t count) {
    if (count > std::numeric_limits<std::size_t>::max() - total)
        throw std::overflow_error("Scene replay item count overflow");
    total += count;
}

// The caller checks basic resource indices and nonzero instance count first.
[[nodiscard]] inline std::size_t countStaticReplayBatchItems(
    const SceneHandle& handle, const StaticReplayBatch& batch) {
    if (batch.instanceCount - 1 > std::numeric_limits<std::uint32_t>::max() - batch.firstInstance)
        throw std::overflow_error("Scene replay instance range exceeds the draw ABI");

    const auto& mesh = *handle.meshes[batch.meshIndex];
    if (!batch.chunkBounds.empty()) {
        // Match the external chunk draw's complete coverage and bounds checks.
        if (batch.chunkBounds.size() != mesh.chunks().size() ||
            !mesh.hasCompleteTriangleChunkPartition())
            throw std::invalid_argument("Scene replay requires complete static chunk coverage");
        for (const auto& bound : batch.chunkBounds) {
            if (!std::isfinite(bound.center.x) || !std::isfinite(bound.center.y) ||
                !std::isfinite(bound.center.z) || !std::isfinite(bound.radius) || bound.radius < 0.0f)
                throw std::invalid_argument("Scene replay requires finite nonnegative chunk bounds");
        }
    }
    return batch.chunkBounds.empty() ? 1u : batch.chunkBounds.size();
}

[[nodiscard]] inline std::size_t countDynamicReplayObjectItems(
    const SceneHandle& handle, const SceneReplayObject& object) {
    if (!hasBasicDynamicObjectInputs(handle, object))
        throw std::runtime_error("Scene replay references an invalid adopted object");
    const auto chunks = handle.meshes[object.meshIndex]->chunks().size();
    // A skinned instance owns its palette/range, so C chunks and K instances
    // emit C*K items. Ordinary instancing emits C items for the whole group.
    const auto copies = object.hasSkinning && !object.instances.empty()
        ? object.instances.size() : std::size_t{1};
    if (copies != 0 && chunks > std::numeric_limits<std::size_t>::max() / copies)
        throw std::overflow_error("Scene replay item count overflow");
    return chunks * copies;
}

// The corresponding count pass has validated every selected dynamic mesh index.
inline void addDynamicReplayInstanceBytes(
    std::size_t& total, const SceneHandle& handle, const SceneReplayObject& object) {
    if (object.staticBatched || object.instances.empty() ||
        handle.meshes[object.meshIndex]->chunks().empty()) return;
    const auto count = object.instances.size();
    if (count > std::numeric_limits<std::size_t>::max() / sizeof(InstanceData))
        throw std::overflow_error("Scene replay dynamic instance byte count overflow");
    const auto bytes = count * sizeof(InstanceData);
    if (bytes > std::numeric_limits<std::size_t>::max() - total)
        throw std::overflow_error("Scene replay dynamic instance byte count overflow");
    total += bytes;
}

} // namespace detail

[[nodiscard]] inline std::size_t countSceneReplayItems(const SceneHandle& handle) {
    std::size_t total = 0;
    for (const auto& batch : handle.staticOpaqueBatches) {
        // Missing buffer can suppress replay; retaining these is an upper bound.
        if (!detail::hasBasicStaticBatchInputs(handle, batch)) continue;
        detail::addSceneReplayItems(total, detail::countStaticReplayBatchItems(handle, batch));
    }
    for (const auto& object : handle.objects) {
        if (object.staticBatched) continue;
        detail::addSceneReplayItems(total, detail::countDynamicReplayObjectItems(handle, object));
    }
    return total;
}

// Cold pre-cull budget for independently replaying a source-ordinal window.
// Objects must be ordered by source ordinal, as required by objectsInSourceRange;
// gaps are included in the window width and an empty selection counts zero.
// A selected static object requires its individually retained batch range and
// instance buffer; invalid selected references, ranges or batches throw. Native
// buffer capacity and material liveness are not validated. The result can be an
// upper bound (for example, when translucent pipelines are unavailable), does
// not reserve queue capacity, and does not guarantee a successful submission.
[[nodiscard]] inline std::size_t countSceneSourceRangeItems(
    const SceneHandle& handle, std::size_t firstSourceObject, std::size_t sourceCount) {
    std::size_t total = 0;
    for (const auto& object : handle.objectsInSourceRange(firstSourceObject, sourceCount)) {
        if (!object.staticBatched) {
            detail::addSceneReplayItems(total, detail::countDynamicReplayObjectItems(handle, object));
            continue;
        }
        const auto batches = detail::individualStaticReplayBatches(handle, object);
        if (batches.empty())
            throw std::invalid_argument("Scene replay references an unavailable individual static range");
        for (const auto& batch : batches) {
            if (!detail::hasBasicStaticBatchInputs(handle, batch))
                throw std::invalid_argument("Scene replay references an invalid static batch");
            const auto batchItems = detail::countStaticReplayBatchItems(handle, batch);
            detail::addSceneReplayItems(total, batchItems);
        }
    }
    return total;
}

// Cold, allocation-free upper bounds for pre-cull queue items and dynamic
// instance payload bytes. Suppressed submissions, such as unavailable
// translucent pipelines or a missing static buffer, can reduce actual
// consumption. Bytes exclude resident instance data and native VRAM. When all
// estimated dynamic submissions occur, payload bytes equal arena consumption
// with a 16-byte aligned initial offset. An unaligned initial offset may need
// at most 15 additional bytes of initial alignment padding.
// These estimates do not reserve capacity, validate material liveness, or
// guarantee submission. The handle must remain immutable across both passes.
[[nodiscard]] inline SceneReplayCost estimateSceneReplayCost(const SceneHandle& handle) {
    SceneReplayCost cost{};
    cost.queueItems = countSceneReplayItems(handle);
    for (const auto& object : handle.objects)
        detail::addDynamicReplayInstanceBytes(cost.dynamicInstanceBytes, handle, object);
    return cost;
}

// Uses the same source-window ordering, eligibility and validation as
// countSceneSourceRangeItems, including strict individual static eligibility.
[[nodiscard]] inline SceneReplayCost estimateSceneSourceRangeCost(
    const SceneHandle& handle, std::size_t firstSourceObject, std::size_t sourceCount) {
    SceneReplayCost cost{};
    cost.queueItems = countSceneSourceRangeItems(handle, firstSourceObject, sourceCount);
    for (const auto& object : handle.objectsInSourceRange(firstSourceObject, sourceCount))
        detail::addDynamicReplayInstanceBytes(cost.dynamicInstanceBytes, handle, object);
    return cost;
}

} // namespace mgfx::scene
