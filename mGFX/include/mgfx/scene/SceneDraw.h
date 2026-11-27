#pragma once

// Canonical replay of an immutable SceneHandle into the mGFX draw queue.
// Adoption owns publication; replay interprets the published facts without
// retaining application animation/visibility policy or copying resident data.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "mgfx/Drawable.h"
#include "mgfx/scene/SceneHandle.h"
#include "mgfx/scene/SceneReplayAccess.h"
#include "mgfx/scene/SceneReplayData.h"

namespace mgfx::scene {

namespace detail {
template <typename Submission>
inline void submitPreflightedStaticSceneBatch(
    Submission& draw, const SceneHandle& handle, const StaticReplayBatch& batch,
    const math::mat4& placement, const math::vec4& presentationTint,
    float emissiveScale, bool allowShadows,
    std::optional<ArcLengthPulseParams> arcLengthPulse) {
    DrawOptions options{};
    options.visibility             = batch.visibility;
    options.features.windSway       = batch.windSway;
    options.features.shadows        = batch.castShadows && allowShadows;
    options.features.emissiveScale  = emissiveScale;
    options.features.arcLengthPulse = arcLengthPulse;
    // Object transforms/tints are already baked into the resident stream.
    draw.drawExternalInstancedBounded(
        *handle.meshes[batch.meshIndex], handle.effectiveStaticBatchMaterial(batch),
        handle.staticInstanceBuffer->handle(),
        static_cast<VkDeviceSize>(batch.instanceByteOffset), batch.instanceCount,
        batch.bounds, placement, presentationTint, options,
        batch.firstInstance, batch.chunkBounds,
        batch.affine64 || handle.staticInstancesAffine64);
}

template <typename Submission>
inline void submitStaticSceneBatch(
    Submission& draw, const SceneHandle& handle, const StaticReplayBatch& batch,
    const math::mat4& placement, const math::vec4& presentationTint,
    float emissiveScale, bool allowShadows,
    std::optional<ArcLengthPulseParams> arcLengthPulse) {
    if (!hasBasicStaticBatchInputs(handle, batch)) return;
    submitPreflightedStaticSceneBatch(draw, handle, batch, placement, presentationTint,
                                      emissiveScale, allowShadows, arcLengthPulse);
}

template <typename Submission>
inline void submitDynamicSceneObject(
    Submission& draw, const SceneHandle& handle, const SceneReplayObject& object,
    const math::mat4& placement, const math::vec4& presentationTint,
    float emissiveScale, bool allowShadows,
    std::optional<ArcLengthPulseParams> arcLengthPulse) {
    const auto& mesh = *handle.meshes[object.meshIndex];
    const auto material = handle.materials[object.materialIndex];
    const math::mat4 model = placement * object.transform;
    const math::vec4 tint = object.baseColorTint * presentationTint;
    DrawOptions options{};
    options.hasSkinning             = object.hasSkinning;
    options.visibility              = object.visibility;
    options.features.windSway       = object.windSway;
    options.features.shadows        = object.castShadows && allowShadows;
    options.features.emissiveScale  = emissiveScale;
    options.features.arcLengthPulse = arcLengthPulse;

    // Identity belongs to one rigid object, never to its instance population.
    // Frame admission still decides whether an accepted predecessor is usable.
    if (!object.hasSkinning && object.instances.empty()) {
        options.temporalObject = object.temporalObject;
    }
    if (!object.instances.empty()) {
        const auto instances = std::span<const InstanceData>(object.instances);
        if (object.translucent) {
            draw.drawTranslucentInstanced(mesh, material, instances, model, tint, options);
        } else {
            draw.drawInstanced(mesh, material, instances, model, tint, options);
        }
    } else if (object.translucent) {
        draw.drawTranslucent(mesh, material, model, tint, options);
    } else {
        draw.draw(mesh, material, model, tint, options);
    }
}

// Basic replay eligibility is shared by individual and source-range replay.
// It does not establish native buffer ranges, material liveness, or whether
// the subsequent queue submission can complete.
[[nodiscard]] inline bool hasBasicSceneObjectInputs(
    const SceneHandle& handle, const SceneReplayObject& object) noexcept {
    if (object.staticBatched) {
        const auto batches = individualStaticReplayBatches(handle, object);
        if (batches.empty()) return false;
        for (const auto& batch : batches) {
            if (!hasBasicStaticBatchInputs(handle, batch)) return false;
        }
        return true;
    }
    return hasBasicDynamicObjectInputs(handle, object);
}

// Preflight covers CPU access only. The handle must remain immutable during
// submission; native validation and queue exceptions retain their usual behavior.
template <typename Submission>
inline void submitPreflightedSceneObject(
    Submission& draw, const SceneHandle& handle, const SceneReplayObject& object,
    const math::mat4& placement, const math::vec4& presentationTint,
    float emissiveScale, bool allowShadows,
    std::optional<ArcLengthPulseParams> arcLengthPulse) {
    if (object.staticBatched) {
        const auto batches = std::span<const StaticReplayBatch>(handle.staticOpaqueBatches)
            .subspan(object.firstStaticBatch, object.staticBatchCount);
        for (const auto& batch : batches) {
            submitPreflightedStaticSceneBatch(draw, handle, batch, placement, presentationTint,
                                              emissiveScale, allowShadows, arcLengthPulse);
        }
    } else {
        submitDynamicSceneObject(draw, handle, object, placement, presentationTint,
                                 emissiveScale, allowShadows, arcLengthPulse);
    }
}

// objectIndex addresses the compact adopted list, not Scene::objects. The
// sourceObjectIndex retained on each object provides the authored identity.
// A merged static object cannot be replayed independently: request
// preserveIndividualReplay before adoption instead of falling back to a rigid
// draw that would silently omit its resident instances.
template <typename Submission>
[[nodiscard]] inline bool submitSceneObject(
    Submission& draw, const SceneHandle& handle, std::size_t objectIndex,
    const math::mat4& placement = math::mat4(1.0f),
    const math::vec4& presentationTint = math::vec4(1.0f),
    float emissiveScale = 1.0f, bool allowShadows = true,
    std::optional<ArcLengthPulseParams> arcLengthPulse = std::nullopt) {
    if (objectIndex >= handle.objects.size()) return false;
    const auto& object = handle.objects[objectIndex];
    if (!hasBasicSceneObjectInputs(handle, object)) return false;
    submitPreflightedSceneObject(draw, handle, object, placement, presentationTint,
                                 emissiveScale, allowShadows, arcLengthPulse);
    return true;
}

template <typename Submission>
[[nodiscard]] inline bool submitSceneSourceRange(
    Submission& draw, const SceneHandle& handle,
    std::size_t firstSourceObject, std::size_t sourceCount,
    const math::mat4& placement = math::mat4(1.0f),
    const math::vec4& presentationTint = math::vec4(1.0f),
    float emissiveScale = 1.0f, bool allowShadows = true,
    std::optional<ArcLengthPulseParams> arcLengthPulse = std::nullopt) {
    const auto selected = handle.objectsInSourceRange(firstSourceObject, sourceCount);
    for (const auto& object : selected) {
        if (!hasBasicSceneObjectInputs(handle, object)) return false;
    }
    for (const auto& object : selected) {
        submitPreflightedSceneObject(draw, handle, object, placement, presentationTint,
                                     emissiveScale, allowShadows, arcLengthPulse);
    }
    return true;
}

template <typename Submission>
inline void submitSceneHandle(
    Submission& draw, const SceneHandle& handle,
    const math::mat4& placement = math::mat4(1.0f),
    const math::vec4& presentationTint = math::vec4(1.0f),
    float emissiveScale = 1.0f, bool allowShadows = true,
    std::optional<ArcLengthPulseParams> arcLengthPulse = std::nullopt) {
    // Whole-scene replay emits each resident batch once, including batches
    // retained for individual replay. It never traverses per-object ranges.
    if (handle.staticInstanceBuffer) {
        for (const auto& batch : handle.staticOpaqueBatches) {
            submitStaticSceneBatch(draw, handle, batch, placement, presentationTint,
                                  emissiveScale, allowShadows, arcLengthPulse);
        }
    }
    for (std::size_t i = 0; i < handle.objects.size(); ++i) {
        if (handle.objects[i].staticBatched) continue;
        (void)submitSceneObject(draw, handle, i, placement, presentationTint,
                                emissiveScale, allowShadows, arcLengthPulse);
    }
}

} // namespace detail

inline void drawSceneHandle(
    Drawable& draw, const SceneHandle& handle,
    const math::mat4& placement = math::mat4(1.0f),
    const math::vec4& presentationTint = math::vec4(1.0f),
    float emissiveScale = 1.0f, bool allowShadows = true,
    std::optional<ArcLengthPulseParams> arcLengthPulse = std::nullopt) {
    detail::submitSceneHandle(draw, handle, placement, presentationTint,
                             emissiveScale, allowShadows, arcLengthPulse);
}

inline void drawSceneHandle(
    DrawQueue& draw, const SceneHandle& handle,
    const math::mat4& placement = math::mat4(1.0f),
    const math::vec4& presentationTint = math::vec4(1.0f),
    float emissiveScale = 1.0f, bool allowShadows = true,
    std::optional<ArcLengthPulseParams> arcLengthPulse = std::nullopt) {
    detail::submitSceneHandle(draw, handle, placement, presentationTint,
                             emissiveScale, allowShadows, arcLengthPulse);
}

// Replay one adopted object with caller-owned placement/tint. Invalid object
// or basic resource inputs, and static objects without an individual batch
// range, return false before submitting any part of that object. Exceptions
// during submission retain the draw queue's existing behavior. External resident
// draws currently do not supply rigid temporal history.
[[nodiscard]] inline bool drawSceneObject(
    Drawable& draw, const SceneHandle& handle, std::size_t objectIndex,
    const math::mat4& placement = math::mat4(1.0f),
    const math::vec4& presentationTint = math::vec4(1.0f),
    float emissiveScale = 1.0f, bool allowShadows = true,
    std::optional<ArcLengthPulseParams> arcLengthPulse = std::nullopt) {
    return detail::submitSceneObject(draw, handle, objectIndex, placement,
                                    presentationTint, emissiveScale,
                                    allowShadows, arcLengthPulse);
}

[[nodiscard]] inline bool drawSceneObject(
    DrawQueue& draw, const SceneHandle& handle, std::size_t objectIndex,
    const math::mat4& placement = math::mat4(1.0f),
    const math::vec4& presentationTint = math::vec4(1.0f),
    float emissiveScale = 1.0f, bool allowShadows = true,
    std::optional<ArcLengthPulseParams> arcLengthPulse = std::nullopt) {
    return detail::submitSceneObject(draw, handle, objectIndex, placement,
                                    presentationTint, emissiveScale,
                                    allowShadows, arcLengthPulse);
}

// Replay the adopted objects in a source-ordinal window, including gaps from
// omitted source objects. The handle's objects must be ordered by source ordinal
// as required by objectsInSourceRange. Every selected object must pass basic
// eligibility before any is submitted; static objects require an individually
// retained batch range (preserveIndividualReplay at adoption). Empty selections
// succeed without calls. True means basic preflight succeeded, not that any item
// was drawn or presented. Native validation and queue exceptions retain their
// existing behavior and may leave earlier submissions in the queue.
[[nodiscard]] inline bool drawSceneSourceRange(
    Drawable& draw, const SceneHandle& handle,
    std::size_t firstSourceObject, std::size_t sourceCount,
    const math::mat4& placement = math::mat4(1.0f),
    const math::vec4& presentationTint = math::vec4(1.0f),
    float emissiveScale = 1.0f, bool allowShadows = true,
    std::optional<ArcLengthPulseParams> arcLengthPulse = std::nullopt) {
    return detail::submitSceneSourceRange(draw, handle, firstSourceObject, sourceCount,
                                          placement, presentationTint, emissiveScale,
                                          allowShadows, arcLengthPulse);
}

[[nodiscard]] inline bool drawSceneSourceRange(
    DrawQueue& draw, const SceneHandle& handle,
    std::size_t firstSourceObject, std::size_t sourceCount,
    const math::mat4& placement = math::mat4(1.0f),
    const math::vec4& presentationTint = math::vec4(1.0f),
    float emissiveScale = 1.0f, bool allowShadows = true,
    std::optional<ArcLengthPulseParams> arcLengthPulse = std::nullopt) {
    return detail::submitSceneSourceRange(draw, handle, firstSourceObject, sourceCount,
                                          placement, presentationTint, emissiveScale,
                                          allowShadows, arcLengthPulse);
}

} // namespace mgfx::scene
