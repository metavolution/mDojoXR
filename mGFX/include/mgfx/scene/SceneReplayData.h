#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "mgfx/math/Types.h"
#include "mgfx/scene/InstanceData.h"
#include "mgfx/TemporalObjectId.h"
#include "mgfx/VisibilityPolicy.h"

namespace mgfx::scene {

// Indices address an adopting owner's resource tables; these records neither
// retain those resources nor establish their liveness.
// CPU replay facts for one contiguous range of scene-owned static instances.
struct StaticReplayBatch {
    static constexpr std::uint32_t kNoDomainArrayMaterial = ~std::uint32_t{0};

    std::uint32_t meshIndex = 0;
    std::uint32_t materialIndex = 0;
    std::uint32_t domainArrayMaterialIndex = kNoDomainArrayMaterial;
    std::uint64_t instanceByteOffset = 0; // Byte offset into handle.staticInstanceBuffer.
    std::uint32_t firstInstance = 0; // Base instance relative to instanceByteOffset.
    std::uint32_t instanceCount = 0;
    math::BoundingSphere bounds{}; // Scene-local aggregate bound.
    bool affine64    = false;
    bool windSway    = false;
    bool castShadows = true;
    // If present, complete bounds in mesh-chunk order, in scene-local space.
    // Empty means replay the whole mesh as one item.
    std::vector<math::BoundingSphere> chunkBounds;
    VisibilityPolicy visibility = VisibilityPolicy::Normal;
};

// One retained object per resolved source object, including static-batched
// objects kept for diagnostics and source identity. Producers assign resource
// indices and transform before publication.
struct SceneReplayObject {
    std::uint32_t meshIndex;
    std::uint32_t materialIndex;
    math::mat4    transform; // World-space, pre-baked by the loader.
    math::vec4    baseColorTint = math::vec4(1.0f);
    bool          translucent   = false;
    bool          hasSkinning   = false;
    bool          windSway      = false;
    bool          castShadows   = true;
    bool          staticBatched = false; // Canonical replay skips its legacy path.
    TemporalObjectId temporalObject{}; // Optional renderer-local observation identity.

    // Non-static replay retains CPU instance records relative to transform.
    std::vector<InstanceData> instances;
    std::size_t sourceObjectIndex = 0; // Source ordinal, including skipped entries.
    // Contiguous static batch range; a zero count means no addressable range.
    std::size_t firstStaticBatch = 0;
    std::size_t staticBatchCount = 0;
    VisibilityPolicy visibility = VisibilityPolicy::Normal;
};

// Objects must be sorted by sourceObjectIndex (adoption uses strictly increasing
// ordinals). Count is the source-ordinal width, including gaps. The returned
// span borrows the input storage and cannot outlive it. Subtraction avoids
// overflow when first/count extends beyond size_t's maximum.
[[nodiscard]] inline std::span<const SceneReplayObject> objectsInSourceRange(
    std::span<const SceneReplayObject> objects, std::size_t first, std::size_t count) noexcept {
    if (count == 0) return {};
    const auto begin = std::lower_bound(
        objects.begin(), objects.end(), first,
        [](const SceneReplayObject& object, std::size_t index) {
            return object.sourceObjectIndex < index;
        });
    const auto end = std::lower_bound(
        begin, objects.end(), count,
        [first](const SceneReplayObject& object, std::size_t length) {
            return object.sourceObjectIndex - first < length;
        });
    return {begin, end};
}

} // namespace mgfx::scene
