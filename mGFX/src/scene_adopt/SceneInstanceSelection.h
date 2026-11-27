#pragma once

#include <cstddef>

#include "mgfx/scene/DynamicInstance.h"
#include "mgfx/scene/Scene.h"

namespace mgfx::scene_adopt {

struct SceneObjectSelection {
    bool retained = false;
    bool translucent = false;
    bool staticBatched = false;
    std::size_t instanceCount = 0;
};

// Match the records built by StaticBatchZoner without constructing a batch.
[[nodiscard]] inline SceneObjectSelection selectSceneObject(
    const scene::Scene& source, const scene::SceneObject& object,
    bool refractionEnabled) noexcept {
    if (object.mesh < 0 || object.material < 0) return {};
    const auto meshIndex = static_cast<std::size_t>(object.mesh);
    const auto materialIndex = static_cast<std::size_t>(object.material);
    if (meshIndex >= source.meshes.size() || materialIndex >= source.materials.size()) return {};
    const auto& mesh = source.meshes[meshIndex];
    if (mesh.vertices.empty() || mesh.indices.empty()) return {};

    const auto& material = source.materials[materialIndex];
    const bool translucent = material.alphaMode == scene::AlphaMode::Blend ||
        (refractionEnabled && material.transmission > 0.0f);
    const bool staticBatched = !translucent && !object.hasSkinning;
    std::size_t count = scene::explicitInstanceCount(object);
    if (count == 0 && (staticBatched || scene::needsSingleDynamicInstance(object))) count = 1;
    return {true, translucent, staticBatched, count};
}

} // namespace mgfx::scene_adopt
