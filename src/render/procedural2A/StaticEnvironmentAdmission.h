#pragma once

#include "mgfx/scene/SceneHandle.h"
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace mdojo {

struct StaticEnvironmentReplayFacts {
    std::uint32_t batches = 0;
    std::uint32_t items = 0;
};

// Cold admission shared by complete, opaque static 2A rooms. Count the native
// replay expansion (including mesh chunks), not the source material groups.
// This borrows the privately adopted candidate; it never publishes or draws it.
inline StaticEnvironmentReplayFacts admitStaticEnvironment(
    const mgfx::scene::SceneHandle& scene, std::uint32_t replayLimit,
    std::string_view roomName) {
    const auto reject = [roomName](std::string_view reason) {
        throw std::runtime_error(std::string(roomName) + ": " + std::string(reason));
    };
    if (scene.failedTextureDecodes || !scene.staticInstanceBuffer || scene.staticOpaqueBatches.empty())
        reject("requires complete opaque static adoption");
    for (const auto& object : scene.objects)
        if (!object.staticBatched || object.windSway || object.hasSkinning || object.translucent)
            reject("contains an unsupported native object");

    std::uint64_t items = 0;
    for (const auto& batch : scene.staticOpaqueBatches) {
        if (batch.windSway || !batch.instanceCount || batch.meshIndex >= scene.meshes.size() ||
            !scene.meshes[batch.meshIndex] || batch.materialIndex >= scene.materials.size())
            reject("invalid native batch");
        const auto count = std::max(std::size_t(1), batch.chunkBounds.size());
        // Subtract before adding so malformed expansion cannot wrap the sum.
        if (count > replayLimit - items) reject("native replay budget exceeded");
        items += count;
    }
    // Every batch contributes at least one item; the admitted limit bounds both.
    return {static_cast<std::uint32_t>(scene.staticOpaqueBatches.size()),
            static_cast<std::uint32_t>(items)};
}
} // namespace mdojo
