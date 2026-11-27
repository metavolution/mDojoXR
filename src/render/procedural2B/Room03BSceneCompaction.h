#pragma once

// Pure-CPU Static Batch Coalescing & Sub-Scene Compaction (`Room03BSceneCompaction.h`).
//
// Extracted from `Room03BAdmission.h` so `compactRoom03BStaticBatchVector` and
// `extractCompactedSubScene` can be verified by standalone headless contract
// tests without requiring Vulkan or `mGFX::procedural2B` link closures.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "mgfx/math/Bounds.h"
#include "mgfx/scene/Scene.h"

namespace mdojo::procedural2B {

// Adoption stores compatible zoned batches as contiguous slices of the same
// immutable instance buffer. Coalesce those slices for this bounded indoor
// room before publishing its draw cache. Instance data is untouched; the
// conservative union trades some spatial culling precision for fewer draws.
template <typename Batch>
inline void compactRoom03BStaticBatchVector(
    std::vector<Batch>& staticOpaqueBatches,
    float maxMergedRadius = std::numeric_limits<float>::infinity()) {
    (void)mgfx::scene::coalesceContiguousStaticBatches(
        staticOpaqueBatches, maxMergedRadius, /*coalesceWindBatches=*/false);
}

[[nodiscard]] inline mgfx::scene::Scene extractCompactedSubScene(
    const mgfx::scene::Scene& src,
    std::span<const std::size_t> objectIndices,
    const std::string& uriSuffix) {
    mgfx::scene::Scene dst{};
    dst.sourcePath = src.sourcePath + uriSuffix;
    dst.sourceFormat = src.sourceFormat;
    dst.preferStaticChunkReplay = src.preferStaticChunkReplay;
    dst.preferCompactRigidVertices = src.preferCompactRigidVertices;
    dst.preferDomainArrayCoalescing = src.preferDomainArrayCoalescing;
    dst.staticBatchRadiusScale = src.staticBatchRadiusScale;
    dst.minChunkReplayRadius = src.minChunkReplayRadius;
    dst.maxCoalescedBatchRadius = src.maxCoalescedBatchRadius;

    std::unordered_map<mgfx::scene::MeshIndex, mgfx::scene::MeshIndex> meshRemap;
    std::unordered_map<mgfx::scene::MaterialIndex, mgfx::scene::MaterialIndex> matRemap;
    std::unordered_map<mgfx::scene::TextureIndex, mgfx::scene::TextureIndex> texRemap;

    auto remapTexture = [&](mgfx::scene::TextureIndex tid) -> mgfx::scene::TextureIndex {
        if (tid < 0 || static_cast<std::size_t>(tid) >= src.textures.size()) {
            return mgfx::scene::kNoTexture;
        }
        const auto it = texRemap.find(tid);
        if (it != texRemap.end()) {
            return it->second;
        }
        const auto newIdx = static_cast<mgfx::scene::TextureIndex>(dst.textures.size());
        dst.textures.push_back(src.textures[static_cast<std::size_t>(tid)]);
        texRemap.emplace(tid, newIdx);
        return newIdx;
    };

    auto remapMaterial = [&](mgfx::scene::MaterialIndex mid) -> mgfx::scene::MaterialIndex {
        const auto it = matRemap.find(mid);
        if (it != matRemap.end()) {
            return it->second;
        }
        mgfx::scene::MaterialDef mat = src.materials[static_cast<std::size_t>(mid)];
        mat.baseColor               = remapTexture(mat.baseColor);
        mat.metallicRoughness       = remapTexture(mat.metallicRoughness);
        mat.normal                  = remapTexture(mat.normal);
        mat.occlusion               = remapTexture(mat.occlusion);
        mat.emissive                = remapTexture(mat.emissive);
        mat.transmissionTex         = remapTexture(mat.transmissionTex);
        mat.specularTex             = remapTexture(mat.specularTex);
        mat.specularColorTex        = remapTexture(mat.specularColorTex);
        mat.thicknessTex            = remapTexture(mat.thicknessTex);
        mat.iridescenceTex          = remapTexture(mat.iridescenceTex);
        mat.iridescenceThicknessTex = remapTexture(mat.iridescenceThicknessTex);
        mat.sheenColorTex           = remapTexture(mat.sheenColorTex);
        mat.sheenRoughnessTex       = remapTexture(mat.sheenRoughnessTex);
        mat.clearcoatTex            = remapTexture(mat.clearcoatTex);
        mat.clearcoatRoughnessTex   = remapTexture(mat.clearcoatRoughnessTex);
        mat.clearcoatNormalTex      = remapTexture(mat.clearcoatNormalTex);
        mat.anisotropyTex           = remapTexture(mat.anisotropyTex);

        const auto newIdx = static_cast<mgfx::scene::MaterialIndex>(dst.materials.size());
        dst.materials.push_back(std::move(mat));
        matRemap.emplace(mid, newIdx);
        return newIdx;
    };

    auto remapMesh = [&](mgfx::scene::MeshIndex meshId) -> mgfx::scene::MeshIndex {
        const auto it = meshRemap.find(meshId);
        if (it != meshRemap.end()) {
            return it->second;
        }
        const auto newIdx = static_cast<mgfx::scene::MeshIndex>(dst.meshes.size());
        dst.meshes.push_back(src.meshes[static_cast<std::size_t>(meshId)]);
        meshRemap.emplace(meshId, newIdx);
        return newIdx;
    };

    for (const std::size_t objIdx : objectIndices) {
        if (objIdx >= src.objects.size()) continue;
        const auto& srcObj = src.objects[objIdx];
        if (srcObj.mesh < 0 || static_cast<std::size_t>(srcObj.mesh) >= src.meshes.size() ||
            srcObj.material < 0 || static_cast<std::size_t>(srcObj.material) >= src.materials.size()) {
            continue;
        }
        mgfx::scene::SceneObject copy = srcObj;
        copy.mesh = remapMesh(srcObj.mesh);
        copy.material = remapMaterial(srcObj.material);
        dst.objects.push_back(std::move(copy));
    }

    return dst;
}

}  // namespace mdojo::procedural2B
