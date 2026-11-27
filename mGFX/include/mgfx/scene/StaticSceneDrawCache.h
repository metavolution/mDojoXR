#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include "mgfx/DrawQueue.h"
#include "mgfx/scene/SceneHandle.h"

namespace mgfx::scene {

// CPU submission values and exact-input world bounds only: never retain frame
// classification, arena instances, visibility or Vulkan commands. The immutable
// adopted handle and its producer queue must outlive this cache. Keep all three inside
// one presentation generation; moving/replacing the source requires a new cache.
class StaticSceneDrawCache {
public:
    explicit StaticSceneDrawCache(const SceneHandle& source, bool enabled = true) : m_source(source) {
        if (!enabled || !source.staticInstanceBuffer ||
            std::any_of(source.objects.begin(), source.objects.end(),
                [](const auto& object) { return !object.staticBatched; })) return;

        std::size_t count = 0;
        for (const auto& batch : source.staticOpaqueBatches) {
            if (batch.windSway) return;
            if (batch.meshIndex >= source.meshes.size() ||
                batch.materialIndex >= source.materials.size() ||
                !source.meshes[batch.meshIndex] || batch.instanceCount == 0) continue;
            const auto batchCount = batch.chunkBounds.empty() ? 1 : batch.chunkBounds.size();
            if (batchCount > kDefaultDrawItemCapacity - count) return;
            count += batchCount;
        }
        // No allocation at a frame-key miss. Larger/unsupported sources retain
        // ordinary submission and its existing capacity/failure semantics.
        m_items.reserve(count);
        m_materials.reserve(count);
        for (const auto& batch : source.staticOpaqueBatches) {
            if (batch.meshIndex >= source.meshes.size() ||
                batch.materialIndex >= source.materials.size() ||
                !source.meshes[batch.meshIndex] || batch.instanceCount == 0) continue;
            const auto handle = source.effectiveStaticBatchMaterial(batch);
            if (std::none_of(m_materials.begin(), m_materials.end(),
                    [handle](const auto& material) { return material.handle == handle; }))
                m_materials.push_back({handle, {}, {}});
        }
        // Entries stay alive at fixed addresses until this cache is destroyed.
        // Re-keying overwrites values; it never erases borrowed frame pointers.
        m_worldBounds.resize(count);
        m_itemLimit = count;
    }
    StaticSceneDrawCache(SceneHandle&&, bool = true) = delete;
    StaticSceneDrawCache(const SceneHandle&&, bool = true) = delete;
    StaticSceneDrawCache(const StaticSceneDrawCache&) = delete;
    StaticSceneDrawCache& operator=(const StaticSceneDrawCache&) = delete;

    [[nodiscard]] std::size_t cachedItemCount() const noexcept {
        return m_ready ? m_items.size() : 0;
    }
    void invalidate() noexcept { m_ready = false; }

private:
    friend class mgfx::DrawQueue;

    [[nodiscard]] bool matches(const DrawQueue* queue, const math::mat4& placement) const noexcept {
        if (!m_ready || m_queue != queue) return false;
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row)
                if (m_placement[column][row] != placement[column][row]) return false;
        return true;
    }
    [[nodiscard]] static bool finitePlacement(const math::mat4& placement) noexcept {
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row)
                if (!std::isfinite(placement[column][row])) return false;
        return true;
    }

    const SceneHandle& m_source;
    const DrawQueue* m_queue = nullptr;
    math::mat4 m_placement{1.0f};
    // Declared before templates, so the borrowers retire before their storage.
    std::vector<DrawQueue::StaticWorldBounds> m_worldBounds;
    std::vector<DrawQueue::Item> m_items;
    struct MaterialSnapshot {
        bool doubleSided = false;
        bool alphaTestedShadow = false;
        bool usesSceneRefraction = false;
        bool usesSceneDepthWater = false;
        MaterialExecutionClass executionClass = MaterialExecutionClass::CorePbr;
        bool hasTerrainLayerBindings = false;
        bool terrainLayersComplete = false;
        bool domainArrayMaterial = false;

        bool operator==(const MaterialSnapshot&) const = default;
    };
    struct MaterialFact {
        MaterialHandle handle;
        MaterialSnapshot accepted;
        MaterialSnapshot candidate;
    };
    // One lookup per distinct material, independent of chunk/draw count.
    std::vector<MaterialFact> m_materials;
    std::size_t m_itemLimit = 0;
    bool m_ready = false;
};

} // namespace mgfx::scene
