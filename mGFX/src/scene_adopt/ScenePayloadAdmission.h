#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

#include "mgfx/SceneAdoptionCapacity.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/TextureDecode.h"
#include "mgfx/scene/TexturePayload.h"

#include "../scene/TexturePreparationWorkspace.h"
#include "SceneInstanceSelection.h"
#include "TextureInputAdmission.h"

namespace mgfx::scene_adopt {

struct ScenePayloadAdmission {
    // Prepared slots leave the corresponding input and probe unused.
    std::vector<TextureInputAdmission> textureInputs;
};

// Counts logical payload bytes per texture slot, independent of cache/alias
// reuse. It excludes encoded bytes, metadata, staging, transient copies, codec
// and validation allocations, and physical GPU allocation overhead.
[[nodiscard]] inline ScenePayloadAdmission admitScenePayload(
    const scene::Scene& source, bool refractionEnabled, std::size_t maxPayloadBytes,
    const scene::TextureDecodeLimits& decodeLimits) {
    std::size_t admittedBytes = 0;
    const auto charge = [&](std::size_t count, std::size_t stride) {
        if (stride != 0 && count > (maxPayloadBytes - admittedBytes) / stride)
            throw SceneAdoptionCapacityError("scene exceeds adoption payload budget");
        admittedBytes += count * stride;
    };
    constexpr auto nativeMax = std::numeric_limits<std::uint32_t>::max();
    for (const auto& mesh : source.meshes) {
        if (mesh.vertices.empty() || mesh.indices.empty()) continue;
        if (mesh.vertices.size() > nativeMax || mesh.indices.size() > nativeMax)
            throw SceneAdoptionCapacityError("scene mesh exceeds native element count range");
        charge(mesh.vertices.size(), sizeof(scene::Vertex));
        charge(mesh.indices.size(), sizeof(std::uint32_t));
    }
    std::size_t staticInstances = 0;
    for (const auto& object : source.objects) {
        const auto selected = selectSceneObject(source, object, refractionEnabled);
        if (!selected.retained) continue;
        if (selected.instanceCount > nativeMax)
            throw SceneAdoptionCapacityError("scene instance count exceeds native range");
        if (selected.staticBatched) {
            if (selected.instanceCount > nativeMax - staticInstances)
                throw SceneAdoptionCapacityError("static instance range exceeds native range");
            staticInstances += selected.instanceCount;
        }
        charge(selected.instanceCount, sizeof(scene::InstanceData));
    }
    if (source.jointMatrices.size() > nativeMax)
        throw SceneAdoptionCapacityError("joint matrix count exceeds native range");
    charge(source.jointMatrices.size(), sizeof(math::mat4));
    for (const auto& texture : source.textures) {
        if (texture.preparedPayload) charge(texture.preparedPayload->bytes().size(), 1);
    }

    ScenePayloadAdmission result;
    result.textureInputs.resize(source.textures.size());
    for (std::size_t i = 0; i < source.textures.size(); ++i) {
        const auto& texture = source.textures[i];
        if (texture.preparedPayload) continue;
        scene::ImageInput input(texture.uri);
        const auto probe = input.probe(decodeLimits);
        try {
            const auto footprint = scene::detail::rgba8MipFootprint(
                probe.width, probe.height,
                texture.mip != scene::TextureSource::MipFilter::Disabled);
            charge(footprint.chainBytes, 1);
        } catch (const std::overflow_error&) {
            throw SceneAdoptionCapacityError("texture mip payload exceeds native size range");
        }
        result.textureInputs[i] = {probe, std::move(input)};
    }
    return result;
}

} // namespace mgfx::scene_adopt
