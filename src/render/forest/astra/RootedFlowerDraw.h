#pragma once

#include "render/DojoForestAstraRoom.h"
#include "mgfx/Drawable.h"
#include "mgfx/scene/SceneHandle.h"

namespace mdojo::forest::astra {

// Two prototype draws, bounded O(flowers), no frame-local heap allocation.
// Same local mesh/root/wind contract as static stems keeps the blossoms attached.
inline void drawRootedFlowers(mgfx::Drawable& draw, const mgfx::scene::SceneHandle& handle,
                              const std::vector<AstraFlowerBatch>& batches,
                              float time, const mgfx::math::mat4& placement) {
    for (const auto& batch : batches) {
        if (batch.meshIndex >= handle.meshes.size() || batch.materialIndex >= handle.materials.size()) continue;
        mgfx::DrawOptions opts{};
        opts.features.windSway = true;
        opts.features.shadows = false;
        auto instances = draw.drawInstancedDirect(*handle.meshes[batch.meshIndex],
            handle.materials[batch.materialIndex], batch.roots.size(), placement,
            mgfx::math::vec4(1), opts,
            batch.hasBounds ? &batch.localBounds : nullptr);
        for (std::size_t i=0; i<instances.size(); ++i) {
            const auto v = evaluateFlowerVisual(batch.seeds[i], time);
            instances[i].model = batch.roots[i];
            instances[i].baseColorTint = mgfx::math::vec4(v.tint, 1.0f);
            instances[i].pbrOverride = {-1.0f, -1.0f, 0.0f, v.emission};
            instances[i].velocity = mgfx::math::vec4(0.0f);
        }
    }
}

} // namespace mdojo::forest::astra
