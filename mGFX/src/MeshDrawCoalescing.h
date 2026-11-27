#pragma once

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "mgfx/DrawQueue.h"
#include "mgfx/pbr/RenderSchema.h"

namespace mgfx::detail {

[[nodiscard]] inline bool sameVec4Exact(const math::vec4& lhs, const math::vec4& rhs) noexcept {
    for (std::size_t component = 0; component < 4; ++component) {
        // Push words can carry typed bit payloads, including an inline-unlit
        // visibility marker in the sign of zero. Numeric equality loses it.
        if (std::bit_cast<std::uint32_t>(lhs[component]) !=
            std::bit_cast<std::uint32_t>(rhs[component])) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline bool sameMat4Exact(const math::mat4& lhs, const math::mat4& rhs) noexcept {
    for (std::size_t column = 0; column < 4; ++column) {
        if (!sameVec4Exact(lhs[column], rhs[column])) return false;
    }
    return true;
}

[[nodiscard]] inline bool sameMeshPushConstantsExact(
    const pbr::MeshPushConstantBlock& lhs,
    const pbr::MeshPushConstantBlock& rhs) noexcept {
    return lhs.renderMode == rhs.renderMode &&
           lhs.shadowCascadeIdx == rhs.shadowCascadeIdx &&
           lhs.shadowMatrixSpace == rhs.shadowMatrixSpace &&
           lhs.featureFlags == rhs.featureFlags &&
           sameMat4Exact(lhs.modelMatrix, rhs.modelMatrix) &&
           sameVec4Exact(lhs.baseColor, rhs.baseColor) &&
           sameVec4Exact(lhs.extraData, rhs.extraData);
}

[[nodiscard]] inline bool sameTemporalPredecessor(const Drawable::Item& first,
                                                  const Drawable::Item& next) noexcept {
    if (first.temporalRigidPredecessorValid != next.temporalRigidPredecessorValid) return false;
    if (!first.temporalRigidPredecessorValid) return true;
    // Instance-history offsets are indexed by gl_InstanceIndex. Distinct
    // draws have not proved that they share one previous-instance span.
    if (((first.temporalTransformIndex | next.temporalTransformIndex) &
         MGFX_TEMPORAL_INSTANCE_INDEX_BIT) != 0u) {
        return false;
    }
    return first.temporalTransformIndex == next.temporalTransformIndex;
}

[[nodiscard]] inline std::uint32_t effectiveFirstIndex(const Drawable::Item& it) noexcept {
    return ((it.mesh && it.dynamicVbo == VK_NULL_HANDLE) ? it.mesh->baseFirstIndex() : 0u) +
           it.firstIndex;
}

[[nodiscard]] inline std::int32_t effectiveVertexOffset(const Drawable::Item& it) noexcept {
    return (it.mesh && it.dynamicVbo == VK_NULL_HANDLE) ? it.mesh->baseVertex() : 0;
}

[[nodiscard]] inline bool sameBoundMeshBuffers(const Drawable::Item& first,
                                               const Drawable::Item& next) noexcept {
    if (first.mesh == next.mesh) return true;
    if (!first.mesh || !next.mesh ||
        first.dynamicVbo != VK_NULL_HANDLE || next.dynamicVbo != VK_NULL_HANDLE) {
        return false;
    }
    const VkBuffer vbo = first.mesh->vertexBuffer();
    const VkBuffer ibo = first.mesh->indexBuffer();
    return vbo != VK_NULL_HANDLE && ibo != VK_NULL_HANDLE &&
           vbo == next.mesh->vertexBuffer() && ibo == next.mesh->indexBuffer();
}

[[nodiscard]] inline bool sameDrawSubmissionBindings(const Drawable::Item& lhs,
                                                     const Drawable::Item& rhs) noexcept {
    return lhs.instanceBuf == rhs.instanceBuf &&
           lhs.instanceOffset == rhs.instanceOffset &&
           lhs.dynamicVbo == rhs.dynamicVbo &&
           lhs.dynamicVboOffset == rhs.dynamicVboOffset &&
           lhs.renderMode == rhs.renderMode &&
           lhs.featureFlags == rhs.featureFlags &&
           lhs.jointOffset == rhs.jointOffset &&
           sameMat4Exact(lhs.groupModel, rhs.groupModel) &&
           sameVec4Exact(lhs.baseColorTint, rhs.baseColorTint) &&
           sameVec4Exact(lhs.extraData, rhs.extraData);
}

// Multi-draw packets are intentionally conservative. The indirect command may
// vary index/instance counts, firstIndex and firstInstance, but every piece of
// Vulkan state and every push-constant value must already be identical. This
// keeps packet formation a playback optimization rather than a new draw-data
// ABI or hidden scene representation.
[[nodiscard]] inline bool canShareOpaqueIndirectPacket(const Drawable::Item& first,
                                                        const Drawable::Item& next) noexcept {
    if (!first.multiDrawPacketEligible || !next.multiDrawPacketEligible) return false;
    if (first.alphaTestedShadow != next.alphaTestedShadow) return false;
    if (!sameTemporalPredecessor(first, next)) return false;
    if (first.isIndirect || next.isIndirect) return false;
    if (first.cullingIndex == Drawable::Item::kNoCullingIndex ||
        next.cullingIndex == Drawable::Item::kNoCullingIndex) {
        return false;
    }
    if (next.cullingIndex != first.cullingIndex + 1u) return false;

    return sameBoundMeshBuffers(first, next) &&
           first.isCompact == next.isCompact &&
           first.rigid32Vertex == next.rigid32Vertex &&
           first.affine64Instance == next.affine64Instance &&
           first.domainArrayMaterial == next.domainArrayMaterial &&
           first.material == next.material &&
           first.hasSkinning == next.hasSkinning &&
           sameDrawSubmissionBindings(first, next);
}

// When GPU indirect culling is inactive (direct-draw tiers or shadow passes
// without an indirect buffer), adjacent spatially-zoned StaticBatches that
// survived CPU frustum culling and occupy contiguous [firstInstance,
// firstInstance + instanceCount) ranges in the same instance buffer can be
// merged into a single vkCmdDrawIndexed call.
[[nodiscard]] inline bool canShareDirectInstanceRun(const Drawable::Item& prev,
                                                    const Drawable::Item& next,
                                                    bool bindMaterial,
                                                    std::uint32_t accumulatedInstanceCount) noexcept {
    if (prev.isIndirect || next.isIndirect) return false;
    if (prev.alphaTestedShadow != next.alphaTestedShadow ||
        prev.isCompact != next.isCompact ||
        prev.rigid32Vertex != next.rigid32Vertex ||
        prev.affine64Instance != next.affine64Instance ||
        prev.domainArrayMaterial != next.domainArrayMaterial) {
        return false;
    }
    // Coalescing changes gl_InstanceIndex coverage. Do not merge any temporal
    // instance run until a shared predecessor span is explicitly proven.
    if (prev.temporalRigidPredecessorValid || next.temporalRigidPredecessorValid) return false;
    if (prev.mesh != next.mesh || !prev.mesh) return false;
    if (prev.indexCount != next.indexCount || prev.firstIndex != next.firstIndex) return false;
    if (bindMaterial && prev.material != next.material) return false;
    // The exclusive end may be unrepresentable even when the last addressed
    // instance is valid. Never let wraparound join it to instance zero, and
    // admit the whole accumulated run rather than only the last pair's count.
    constexpr auto maxCount = std::numeric_limits<std::uint32_t>::max();
    if (prev.instanceCount == 0u || next.instanceCount == 0u ||
        prev.instanceCount > maxCount - prev.firstInstance ||
        next.instanceCount - 1u > maxCount - next.firstInstance ||
        next.instanceCount > maxCount - accumulatedInstanceCount) {
        return false;
    }
    if (next.firstInstance != prev.firstInstance + prev.instanceCount) return false;

    return prev.hasSkinning == next.hasSkinning &&
           sameDrawSubmissionBindings(prev, next);
}

// Fine chunk rejection need not imply one Vulkan command per visible chunk.
// This predicate is used only inside one opaque pipeline bucket. Keeping one
// full-layout unskinned instance preserves primitive order when index ranges
// are joined; the current mesh shaders do not consume per-draw primitive IDs.
[[nodiscard]] inline bool canShareDirectIndexRun(const Drawable::Item& prev,
                                                 const Drawable::Item& next,
                                                 bool bindMaterial = true) noexcept {
    if (prev.isIndirect || next.isIndirect || prev.isCompact || next.isCompact ||
        prev.hasSkinning || next.hasSkinning) {
        return false;
    }
    if (prev.alphaTestedShadow != next.alphaTestedShadow ||
        prev.rigid32Vertex != next.rigid32Vertex ||
        prev.affine64Instance != next.affine64Instance ||
        (bindMaterial && prev.domainArrayMaterial != next.domainArrayMaterial)) {
        return false;
    }
    if (!sameTemporalPredecessor(prev, next)) return false;
    if (!prev.mesh || prev.mesh != next.mesh ||
        prev.instanceCount != 1u || next.instanceCount != 1u ||
        prev.firstInstance != next.firstInstance) {
        return false;
    }

    const std::uint32_t meshIndexCount = prev.mesh->indexCount();
    if (prev.firstIndex > meshIndexCount || prev.indexCount == 0u ||
        prev.indexCount > meshIndexCount - prev.firstIndex) {
        return false;
    }
    // The previous range is in bounds, so equality also admits next.firstIndex
    // before the subtraction. Draw boundaries must fall between triangles.
    if (next.firstIndex != prev.firstIndex + prev.indexCount ||
        next.indexCount == 0u ||
        next.indexCount > meshIndexCount - next.firstIndex ||
        prev.firstIndex % 3u != 0u || prev.indexCount % 3u != 0u ||
        next.indexCount % 3u != 0u) {
        return false;
    }

    return (!bindMaterial || prev.material == next.material) &&
           sameDrawSubmissionBindings(prev, next);
}

[[nodiscard]] inline bool canShareDirectMultiDrawState(const Drawable::Item& first,
                                                       const Drawable::Item& next,
                                                       bool bindMaterial = true) noexcept {
    if (first.isIndirect || next.isIndirect ||
        first.nonIndexedIndirect || next.nonIndexedIndirect) {
        return false;
    }
    if (first.alphaTestedShadow != next.alphaTestedShadow ||
        first.isCompact != next.isCompact ||
        first.rigid32Vertex != next.rigid32Vertex ||
        first.affine64Instance != next.affine64Instance ||
        (bindMaterial && first.domainArrayMaterial != next.domainArrayMaterial)) {
        return false;
    }
    if (!sameTemporalPredecessor(first, next)) return false;
    return sameBoundMeshBuffers(first, next) &&
           (!bindMaterial || first.material == next.material) &&
           first.digitalPanelSet == next.digitalPanelSet &&
           first.hasSkinning == next.hasSkinning &&
           sameDrawSubmissionBindings(first, next);
}

[[nodiscard]] inline bool shouldSkipOuterCascadeSmallCaster(
    const Drawable::Item& it,
    std::uint32_t shadowCascadeIdx,
    std::uint32_t shadowMatrixSpace,
    bool singleCascadeShadow = false) noexcept {
    if (shadowMatrixSpace != pbr::kShadowMatrixSpaceCascade) {
        return false;
    }
    if (shadowCascadeIdx == 0u && !singleCascadeShadow) {
        return false;
    }
    if (!it.cullingEligible || it.isIndirect || it.hasSkinning) {
        return false;
    }
    const float r = it.worldBounds.radius;
    if (!std::isfinite(r) || r <= 0.0f) {
        return false;
    }
    if (singleCascadeShadow && shadowCascadeIdx == 0u) {
        // Single-cascade mobile/XR shadow map spans ~28 m over 1024x1024 (~2.7 cm/texel):
        // skip sub-2-texel micro-casters and small wind-swayed moss/understory tufts.
        if ((it.featureFlags & pbr::kFeatureFlagWindSway) != 0u && r < 0.35f) {
            return true;
        }
        return r < 0.08f;
    }
    // Sub-texel micro-casters or small wind-swayed understory batches in outer cascades
    const float windFoliageThreshold = (shadowCascadeIdx >= 2u) ? 1.65f : 0.75f;
    if ((it.featureFlags & pbr::kFeatureFlagWindSway) != 0u && r < windFoliageThreshold) {
        return true;
    }
    return r < 0.15f;
}

} // namespace mgfx::detail
