#pragma once

// Narrow CPU eligibility checks over an immutable adopted handle. These do not
// validate native buffer capacity, material liveness, or queue submission.
#include <span>

#include "mgfx/scene/SceneHandle.h"

namespace mgfx::scene::detail {

[[nodiscard]] inline bool hasBasicStaticBatchInputs(
    const SceneHandle& handle, const StaticReplayBatch& batch) noexcept {
    return batch.meshIndex < handle.meshes.size() &&
        batch.materialIndex < handle.materials.size() &&
        static_cast<bool>(handle.meshes[batch.meshIndex]) && batch.instanceCount != 0;
}

[[nodiscard]] inline bool hasBasicDynamicObjectInputs(
    const SceneHandle& handle, const SceneReplayObject& object) noexcept {
    return object.meshIndex < handle.meshes.size() &&
        object.materialIndex < handle.materials.size() &&
        static_cast<bool>(handle.meshes[object.meshIndex]);
}

// Borrows the handle's batch storage. Empty also denotes a missing buffer,
// unaddressable merged object, or an invalid individual range.
[[nodiscard]] inline std::span<const StaticReplayBatch> individualStaticReplayBatches(
    const SceneHandle& handle, const SceneReplayObject& object) noexcept {
    const auto first = object.firstStaticBatch;
    const auto count = object.staticBatchCount;
    if (!object.staticBatched || !handle.staticInstanceBuffer || count == 0 ||
        first > handle.staticOpaqueBatches.size() ||
        count > handle.staticOpaqueBatches.size() - first) return {};
    return std::span<const StaticReplayBatch>(handle.staticOpaqueBatches).subspan(first, count);
}

} // namespace mgfx::scene::detail
