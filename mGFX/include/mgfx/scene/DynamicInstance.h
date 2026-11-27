#pragma once

#include <bit>
#include <cstddef>

#include "mgfx/scene/Scene.h"

namespace mgfx::scene {

// Rich instance records take precedence over legacy transforms. A zero result
// means there is no explicit stream; callers choose any implicit-record fallback.
[[nodiscard]] inline std::size_t explicitInstanceCount(const SceneObject& object) noexcept {
    return !object.instanceAttributes.empty()
        ? object.instanceAttributes.size() : object.instanceTransforms.size();
}

// A non-instanced dynamic object normally uses the renderer's identity buffer.
// It needs a real instance record only for skinning or authored overrides.
[[nodiscard]] inline bool needsSingleDynamicInstance(const SceneObject& object) noexcept {
    return object.hasSkinning || !object.instanceTints.empty() ||
           !object.instancePbrOverrides.empty();
}

// The object transform is the draw's group matrix. Instance models are
// relative to it; a solitary object without explicit transforms uses identity.
[[nodiscard]] inline InstanceData makeDynamicInstance(
        const SceneObject& object, std::size_t index = 0) noexcept {
    InstanceData instance{};
    if (!object.instanceAttributes.empty()) {
        if (index < object.instanceAttributes.size()) instance = object.instanceAttributes[index];
    } else {
        if (index < object.instanceTransforms.size()) instance.model = object.instanceTransforms[index];
        if (index < object.instanceTints.size()) instance.baseColorTint = object.instanceTints[index];
        if (index < object.instancePbrOverrides.size()) instance.pbrOverride = object.instancePbrOverrides[index];
    }
    if (object.hasSkinning) {
        instance.pbrOverride.z = std::bit_cast<float>(object.jointOffset);
    }
    return instance;
}

} // namespace mgfx::scene
