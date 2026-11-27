#pragma once

// Pure-`PROCEDURAL2B` 3-Domain GPU Adoption, Static/Wind/Living Partitioning &
// Replay Budget Admission (`Room03BAdmission.h`).
//
// Why this partition matters:
//   `mgfx::scene::StaticSceneDrawCache` caches `SceneHandle`s only when every
//   `staticOpaqueBatch` has `windSway == false` and every object is `staticBatched`.
//   By splitting each compiled domain (`architecture`, `garden`, `floor`) into:
//     1. `staticHandle` (`!living && !windSway && alphaMode == Opaque`) -> 100%
//        cached in `StaticSceneDrawCache` (`draw.drawStaticScene(...)`), with
//        spatial triangle chunk culling (`preferStaticChunkReplay = true`) on
//        room-spanning batches (`bounds.radius >= 3.5m`),
//     2. `windHandle` (`!living && (windSway || alphaMode != Opaque)`) -> GPU
//        `staticInstanceBuffer` replayed with live frame wind sway,
//     3. `Room03BLivingPhaseSlice` (`livingObjects` merged across domains into
//        at most 4 phase-staggered `LivingPhaseBank` buckets `0..3`),
//   98% of sanctuary geometry replays through zero-allocation cached static items
//   while botanical foliage sways in the breeze and L3 conduits pulse with
//   traveling arc-length solitons within `kRoom03BReplayItemLimit`.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "mgfx/Engine.h"
#include "mgfx/math/Bounds.h"
#include "mgfx/procedural2B/core/Proc2BTypes.h"
#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/SceneHandle.h"
#include "mgfx/scene/StaticSceneDrawCache.h"
#include "render/procedural2B/Room03BFacts.h"
#include "render/procedural2B/Room03BSceneCompaction.h"

namespace mdojo::procedural2B {

[[nodiscard]] inline std::size_t countSceneHandleReplayItems(
    const mgfx::scene::SceneHandle& handle) noexcept {
    std::size_t items = 0;
    for (const auto& batch : handle.staticOpaqueBatches) {
        if (batch.meshIndex >= handle.meshes.size() ||
            batch.materialIndex >= handle.materials.size() ||
            !handle.meshes[batch.meshIndex] || batch.instanceCount == 0) {
            continue;
        }
        items += batch.chunkBounds.empty() ? 1u : batch.chunkBounds.size();
    }
    for (const auto& obj : handle.objects) {
        if (!obj.staticBatched) {
            ++items;
        }
    }
    return items;
}

inline void pruneSmallStaticChunkBatches(
    mgfx::scene::SceneHandle& handle,
    float minRadiusForChunking = 3.5f) noexcept {
    (void)mgfx::scene::pruneSmallStaticChunkBatches(
        handle.staticOpaqueBatches, minRadiusForChunking);
}

inline void compactRoom03BStaticBatches(mgfx::scene::SceneHandle& handle) {
    compactRoom03BStaticBatchVector(handle.staticOpaqueBatches, 5.5f);
}

struct Room03BPendingLivingGroup {
    mgfx::scene::Scene subScene{};
    mgfx::procedural2B::LivingPhaseChannel channel{};
    bool populated = false;
};

struct Room03BLivingPhaseSlice {
    mgfx::scene::SceneHandle handle{};
    mgfx::procedural2B::LivingPhaseChannel channel{};
    std::size_t replayItems = 0;
};

// Non-movable in-place adopted domain slice (`StaticSceneDrawCache` borrows `staticHandle`).
struct Room03BAdoptedDomainSlice {
    mgfx::scene::SceneHandle staticHandle{};
    mutable std::optional<mgfx::scene::StaticSceneDrawCache> staticDraws{};
    std::optional<mgfx::scene::SceneHandle> windHandle{};

    std::size_t staticBatches = 0;
    std::size_t staticReplayItems = 0;
    std::size_t windBatches = 0;
    std::size_t windReplayItems = 0;

    Room03BAdoptedDomainSlice() = default;
    Room03BAdoptedDomainSlice(const Room03BAdoptedDomainSlice&) = delete;
    Room03BAdoptedDomainSlice& operator=(const Room03BAdoptedDomainSlice&) = delete;

    void refreshStaticDrawCache() {
        staticDraws.emplace(staticHandle, true);
        staticBatches = staticHandle.staticOpaqueBatches.size();
        staticReplayItems = countSceneHandleReplayItems(staticHandle);
    }

    template <typename EngineT>
    void adoptStaticAndWindScenes(
        EngineT& engine,
        const char* label,
        mgfx::scene::Scene& staticScene,
        mgfx::scene::Scene& windScene) {
        constexpr auto kOptPolicy = mgfx::scene::SceneOptimizationPolicy::spatialDirectDefault();
        if (!staticScene.objects.empty()) {
            staticScene.applyOptimizationPolicy(kOptPolicy);
            staticHandle = engine.adopt(staticScene);
            if (staticHandle.failedTextureDecodes != 0u) {
                throw std::runtime_error(
                    std::string("Room03B static texture decode failure in: ") + label);
            }
            pruneSmallStaticChunkBatches(staticHandle, kOptPolicy.minChunkReplayRadius);
            compactRoom03BStaticBatches(staticHandle);
            refreshStaticDrawCache();
        }
        if (!windScene.objects.empty()) {
            windScene.applyOptimizationPolicy(kOptPolicy);
            windHandle = engine.adopt(windScene);
            if (windHandle->failedTextureDecodes != 0u) {
                throw std::runtime_error(
                    std::string("Room03B wind texture decode failure in: ") + label);
            }
            mgfx::scene::coalesceContiguousStaticBatches(
                windHandle->staticOpaqueBatches, kOptPolicy.maxCoalescedBatchRadius, true);
            windBatches = windHandle->staticOpaqueBatches.size();
            windReplayItems = countSceneHandleReplayItems(*windHandle);
        }
    }

    void adoptDomain(
        mgfx::Engine& engine,
        const char* domainLabel,
        const mgfx::procedural2B::CompiledWorld& compiled,
        std::array<Room03BPendingLivingGroup, 4>& livingBuckets) {
        if (!compiled.receipt.sceneValidationPassed) {
            throw std::runtime_error(
                std::string("Room03B domain failed CPU validation: ") + domainLabel);
        }

        std::unordered_set<std::size_t> livingIndices;
        for (const auto& lb : compiled.livingObjects) {
            livingIndices.insert(lb.objectIndex);
        }

        std::vector<std::size_t> staticObjIndices;
        std::vector<std::size_t> windObjIndices;
        for (std::size_t i = 0; i < compiled.scene.objects.size(); ++i) {
            if (livingIndices.contains(i)) continue;
            const auto& obj = compiled.scene.objects[i];
            if (obj.mesh < 0 || static_cast<std::size_t>(obj.mesh) >= compiled.scene.meshes.size() ||
                obj.material < 0 || static_cast<std::size_t>(obj.material) >= compiled.scene.materials.size()) {
                continue;
            }
            const auto& mat = compiled.scene.materials[static_cast<std::size_t>(obj.material)];
            if (obj.windSway || mat.alphaMode != mgfx::scene::AlphaMode::Opaque || obj.hasSkinning) {
                windObjIndices.push_back(i);
            } else {
                staticObjIndices.push_back(i);
            }
        }

        constexpr auto kOptPolicy = mgfx::scene::SceneOptimizationPolicy::spatialDirectDefault();
        if (!staticObjIndices.empty()) {
            auto staticScene = extractCompactedSubScene(
                compiled.scene, staticObjIndices, std::string("#") + domainLabel + "_static");
            staticScene.applyOptimizationPolicy(kOptPolicy);
            staticHandle = engine.adopt(staticScene);
            if (staticHandle.failedTextureDecodes != 0u) {
                throw std::runtime_error(
                    std::string("Room03B static texture decode failure in domain: ") + domainLabel);
            }
            pruneSmallStaticChunkBatches(staticHandle, kOptPolicy.minChunkReplayRadius);
            compactRoom03BStaticBatches(staticHandle);
            refreshStaticDrawCache();
        }

        if (!windObjIndices.empty()) {
            auto windScene = extractCompactedSubScene(
                compiled.scene, windObjIndices, std::string("#") + domainLabel + "_wind");
            windScene.applyOptimizationPolicy(kOptPolicy);
            windHandle = engine.adopt(windScene);
            if (windHandle->failedTextureDecodes != 0u) {
                throw std::runtime_error(
                    std::string("Room03B wind texture decode failure in domain: ") + domainLabel);
            }
            mgfx::scene::coalesceContiguousStaticBatches(
                windHandle->staticOpaqueBatches, kOptPolicy.maxCoalescedBatchRadius, true);
            windBatches = windHandle->staticOpaqueBatches.size();
            windReplayItems = countSceneHandleReplayItems(*windHandle);
        }

        // Merge living L3 objects into at most 4 phase-staggered buckets across all domains:
        for (const auto& lb : compiled.livingObjects) {
            if (lb.objectIndex >= compiled.scene.objects.size()) continue;
            const std::size_t bucket = lb.channel.phaseGroup % livingBuckets.size();
            const std::size_t singleIdx[1] = {lb.objectIndex};
            auto extracted = extractCompactedSubScene(
                compiled.scene, singleIdx, "#living_tmp");
            if (extracted.objects.empty()) continue;

            auto& dstGroup = livingBuckets[bucket];
            if (!dstGroup.populated) {
                dstGroup.subScene.sourcePath =
                    "procedural2B://room03b#living_phase_" + std::to_string(bucket);
                dstGroup.subScene.preferCompactRigidVertices = kOptPolicy.preferCompactRigidVertices;
                dstGroup.subScene.preferDomainArrayCoalescing = kOptPolicy.preferDomainArrayCoalescing;
                dstGroup.channel = lb.channel;
                dstGroup.populated = true;
            }

            const auto texBase = static_cast<mgfx::scene::TextureIndex>(dstGroup.subScene.textures.size());
            for (auto& tex : extracted.textures) {
                dstGroup.subScene.textures.push_back(std::move(tex));
            }
            const auto shiftTex = [texBase](mgfx::scene::TextureIndex tid) {
                return (tid >= 0) ? (tid + texBase) : mgfx::scene::kNoTexture;
            };

            const auto matBase = static_cast<mgfx::scene::MaterialIndex>(dstGroup.subScene.materials.size());
            for (auto& mat : extracted.materials) {
                mat.baseColor               = shiftTex(mat.baseColor);
                mat.metallicRoughness       = shiftTex(mat.metallicRoughness);
                mat.normal                  = shiftTex(mat.normal);
                mat.occlusion               = shiftTex(mat.occlusion);
                mat.emissive                = shiftTex(mat.emissive);
                mat.transmissionTex         = shiftTex(mat.transmissionTex);
                mat.specularTex             = shiftTex(mat.specularTex);
                mat.specularColorTex        = shiftTex(mat.specularColorTex);
                mat.thicknessTex            = shiftTex(mat.thicknessTex);
                mat.iridescenceTex          = shiftTex(mat.iridescenceTex);
                mat.iridescenceThicknessTex = shiftTex(mat.iridescenceThicknessTex);
                mat.sheenColorTex           = shiftTex(mat.sheenColorTex);
                mat.sheenRoughnessTex       = shiftTex(mat.sheenRoughnessTex);
                mat.clearcoatTex            = shiftTex(mat.clearcoatTex);
                mat.clearcoatRoughnessTex   = shiftTex(mat.clearcoatRoughnessTex);
                mat.clearcoatNormalTex      = shiftTex(mat.clearcoatNormalTex);
                mat.anisotropyTex           = shiftTex(mat.anisotropyTex);
                dstGroup.subScene.materials.push_back(std::move(mat));
            }

            const auto meshBase = static_cast<mgfx::scene::MeshIndex>(dstGroup.subScene.meshes.size());
            for (auto& mesh : extracted.meshes) {
                dstGroup.subScene.meshes.push_back(std::move(mesh));
            }

            for (auto& obj : extracted.objects) {
                obj.mesh += meshBase;
                obj.material += matBase;
                dstGroup.subScene.objects.push_back(std::move(obj));
            }
        }
    }
};

inline void enforceRoom03BReplayItemBudget(
    std::span<Room03BAdoptedDomainSlice* const> domains,
    std::size_t nonStaticReplayItems,
    std::size_t replayItemLimit) {
    auto totalReplayItems = [&]() noexcept {
        std::size_t sum = nonStaticReplayItems;
        for (const auto* domain : domains) {
            if (domain) {
                sum += domain->staticReplayItems;
            }
        }
        return sum;
    };

    while (totalReplayItems() > replayItemLimit) {
        Room03BAdoptedDomainSlice* bestDomain = nullptr;
        std::size_t bestBatchIdx = 0;
        float smallestRadius = std::numeric_limits<float>::infinity();

        for (auto* domain : domains) {
            if (!domain) continue;
            auto& batches = domain->staticHandle.staticOpaqueBatches;
            for (std::size_t b = 0; b < batches.size(); ++b) {
                if (batches[b].chunkBounds.size() <= 1u) continue;
                const float r = std::isfinite(batches[b].bounds.radius)
                                    ? batches[b].bounds.radius
                                    : 0.0f;
                if (!bestDomain || r < smallestRadius) {
                    bestDomain = domain;
                    bestBatchIdx = b;
                    smallestRadius = r;
                }
            }
        }

        if (!bestDomain) {
            break;
        }
        bestDomain->staticHandle.staticOpaqueBatches[bestBatchIdx].chunkBounds.clear();
        compactRoom03BStaticBatches(bestDomain->staticHandle);
        bestDomain->refreshStaticDrawCache();
    }
}

[[nodiscard]] inline std::vector<Room03BLivingPhaseSlice> adoptRoom03BLivingPhaseBuckets(
    mgfx::Engine& engine,
    std::array<Room03BPendingLivingGroup, 4>& buckets) {
    constexpr auto kOptPolicy = mgfx::scene::SceneOptimizationPolicy::spatialDirectDefault();
    std::vector<Room03BLivingPhaseSlice> out;
    out.reserve(buckets.size());
    for (auto& bucket : buckets) {
        if (!bucket.populated || bucket.subScene.objects.empty()) continue;
        bucket.subScene.preferCompactRigidVertices = kOptPolicy.preferCompactRigidVertices;
        bucket.subScene.preferDomainArrayCoalescing = kOptPolicy.preferDomainArrayCoalescing;
        Room03BLivingPhaseSlice slice{};
        slice.handle = engine.adopt(bucket.subScene);
        if (slice.handle.failedTextureDecodes != 0u) {
            throw std::runtime_error("Room03B living slice texture decode failure");
        }
        slice.channel = bucket.channel;
        slice.replayItems = countSceneHandleReplayItems(slice.handle);
        out.push_back(std::move(slice));
    }
    return out;
}

[[nodiscard]] inline std::vector<Room03BLivingPhaseSlice> adoptRoom03BLivingPhaseBuckets(
    mgfx::Engine& engine,
    const std::array<Room03BPendingLivingGroup, 4>& buckets) {
    auto mutableBuckets = buckets;
    return adoptRoom03BLivingPhaseBuckets(engine, mutableBuckets);
}

// ─── Option E1: Unified Static/Wind SceneHandle Merge, Aux-Texture Stripping,
//               Distance-Tiered (> 9 m) OpaqueUnlitTextured Promotion & Provenance ─

enum class Room03BDomainId : std::uint8_t {
    Floor = 0,
    Architecture = 1,
    Garden = 2,
};

struct Room03BUnifiedPartitionStats {
    std::size_t staticMaterialsBefore = 0;
    std::size_t staticMaterialsAfter = 0;
    std::size_t staticTexturesBefore = 0;
    std::size_t staticTexturesAfter = 0;
    std::size_t unlitMaterialsAfter = 0;
    std::size_t pbrMaterialsAfter = 0;
    std::size_t auxTexturesStripped = 0;
    std::size_t duplicatedMixedTextures = 0;
    std::size_t promotedFarObjects = 0;
    std::size_t preservedNearObjects = 0;
    std::size_t promotedFarInstances = 0;
    std::size_t preservedNearInstances = 0;
};

struct Room03BMergedStaticPlan {
    mgfx::scene::Scene staticScene{};
    mgfx::scene::Scene windScene{};
    std::vector<Room03BDomainId> staticMaterialDomains{};
    std::vector<Room03BDomainId> staticTextureDomains{};
    Room03BUnifiedPartitionStats stats{};
};

struct Room03BDomainProvenanceSlice {
    mgfx::scene::TextureSamplingFacts textureSampling{};
    std::shared_ptr<const mgfx::scene::MaterialTextureAssignments> materialTextureAssignments;
    std::shared_ptr<const mgfx::scene::TextureContentFacts> textureContent;
};

[[nodiscard]] inline mgfx::math::BoundingSphere computeMeshLocalBoundingSphere(
    const mgfx::scene::MeshData& mesh) noexcept {
    if (mesh.vertices.empty()) {
        return {mgfx::math::vec3(0.0f), 0.0f};
    }
    mgfx::math::vec3 minP = mesh.vertices[0].position;
    mgfx::math::vec3 maxP = minP;
    for (const auto& v : mesh.vertices) {
        minP = glm::min(minP, v.position);
        maxP = glm::max(maxP, v.position);
    }
    const mgfx::math::vec3 center = 0.5f * (minP + maxP);
    float maxRadiusSq = 0.0f;
    for (const auto& v : mesh.vertices) {
        const mgfx::math::vec3 d = v.position - center;
        maxRadiusSq = std::max(maxRadiusSq, glm::dot(d, d));
    }
    return {center, std::sqrt(maxRadiusSq)};
}

[[nodiscard]] inline float computeWorldMinCourtHorizontalDistanceXZ(
    const mgfx::math::BoundingSphere& localSphere,
    const mgfx::math::mat4& model) noexcept {
    const auto worldSphere = mgfx::math::transformBoundingSphere(localSphere, model);
    if (!std::isfinite(worldSphere.radius)) {
        return 0.0f;
    }
    const float centerDistXZ = std::hypot(worldSphere.center.x, worldSphere.center.z);
    return std::max(0.0f, centerDistXZ - worldSphere.radius);
}

inline std::size_t clearUnlitMaterialAuxTextures(mgfx::scene::MaterialDef& mat) noexcept {
    if (!mat.unlit || mat.analyticUnlitGuides) {
        return 0u;
    }
    std::size_t cleared = 0u;
    auto stripSlot = [&](mgfx::scene::TextureIndex& slot) noexcept {
        if (slot != mgfx::scene::kNoTexture) {
            slot = mgfx::scene::kNoTexture;
            ++cleared;
        }
    };
    stripSlot(mat.metallicRoughness);
    stripSlot(mat.normal);
    stripSlot(mat.occlusion);
    stripSlot(mat.emissive);
    stripSlot(mat.transmissionTex);
    stripSlot(mat.specularTex);
    stripSlot(mat.specularColorTex);
    stripSlot(mat.thicknessTex);
    stripSlot(mat.iridescenceTex);
    stripSlot(mat.iridescenceThicknessTex);
    stripSlot(mat.sheenColorTex);
    stripSlot(mat.sheenRoughnessTex);
    stripSlot(mat.clearcoatTex);
    stripSlot(mat.clearcoatRoughnessTex);
    stripSlot(mat.clearcoatNormalTex);
    stripSlot(mat.anisotropyTex);

    mat.mraoAlphaEmissiveMask = false;
    mat.toksvigRoughnessBaked = false;
    mat.clearcoat = 0.0f;
    mat.clearcoatRoughness = 0.03f;
    mat.iridescenceFactor = 0.0f;
    mat.transmission = 0.0f;
    mat.thickness = 0.0f;
    mat.sheenColorFactor = mgfx::math::vec3(0.0f);
    mat.sheenRoughnessFactor = 0.0f;
    mat.anisotropyStrength = 0.0f;
    return cleared;
}

[[nodiscard]] inline mgfx::math::vec3 computeDistanceTierUnlitIrradiance(
    const std::vector<mgfx::pbr::LightDescriptor>& lights,
    const std::optional<mgfx::pbr::Atmosphere>& atmosphere) noexcept {
    mgfx::math::vec3 zenith{0.18f, 0.28f, 0.45f};
    mgfx::math::vec3 horizon{0.44f, 0.54f, 0.64f};
    mgfx::math::vec3 ground{0.12f, 0.14f, 0.16f};
    float worldRadiance = 0.65f;
    if (atmosphere.has_value()) {
        zenith = atmosphere->zenithTint;
        horizon = atmosphere->horizonTint;
        ground = atmosphere->groundTint;
        worldRadiance = atmosphere->worldRadiance;
    }
    const mgfx::math::vec3 skyEnv = (0.45f * zenith + 0.55f * horizon) * worldRadiance;
    const mgfx::math::vec3 groundEnv = ground * worldRadiance;
    const mgfx::math::vec3 hemiIrrad = 0.65f * skyEnv + 0.35f * groundEnv;

    mgfx::math::vec3 keyColor{1.0f, 0.96f, 0.90f};
    float keyRadiance = 2.0f;
    float bestRadiance = -1.0f;
    for (const auto& l : lights) {
        if (l.kind == mgfx::pbr::LightKind::Directional && l.radiance > bestRadiance) {
            bestRadiance = l.radiance;
            keyColor = l.color;
            keyRadiance = l.radiance;
        }
    }
    const mgfx::math::vec3 sunBounce = keyColor * std::clamp(keyRadiance, 0.0f, 4.0f) * 0.18f;
    constexpr float kAmbientOcclusionScalar = 0.90f;
    return glm::clamp(
        (hemiIrrad + sunBounce) * kAmbientOcclusionScalar + mgfx::math::vec3(0.18f),
        mgfx::math::vec3(0.48f),
        mgfx::math::vec3(1.18f));
}

[[nodiscard]] inline mgfx::scene::MaterialDef makePromotedDistanceUnlitMaterial(
    mgfx::scene::MaterialDef mat,
    const mgfx::math::vec3& irradiance,
    std::size_t* outStrippedAuxCount = nullptr) {
    // Never re-tint materials that were already authored/baked as unlit (`#52`).
    if (mat.unlit) {
        const std::size_t stripped = clearUnlitMaterialAuxTextures(mat);
        if (outStrippedAuxCount) *outStrippedAuxCount += stripped;
        return mat;
    }

    const float metallic = std::clamp(mat.metallicFactor, 0.0f, 1.0f);
    const float roughness = std::clamp(mat.roughnessFactor, 0.04f, 1.0f);
    const float dielectricDiffuse = (1.0f - metallic) * (1.0f - 0.35f * roughness);
    const float metallicReflect = metallic * (0.85f - 0.35f * roughness) * 1.15f;
    const float energyBalance = std::clamp(dielectricDiffuse + metallicReflect, 0.25f, 1.0f);

    if (mat.emissiveStrength > 0.0f &&
        (mat.mraoAlphaEmissiveMask || mat.emissive != mgfx::scene::kNoTexture) &&
        mat.baseColor != mgfx::scene::kNoTexture) {
        // ORME.a carried localized glow; avoid turning an entire opaque-alpha tile emissive.
        const mgfx::math::vec3 avgGlow = mat.emissiveFactor * (0.20f * mat.emissiveStrength);
        mat.baseColorFactor.x += avgGlow.x;
        mat.baseColorFactor.y += avgGlow.y;
        mat.baseColorFactor.z += avgGlow.z;
        mat.emissiveStrength = 0.0f;
    }

    const mgfx::math::vec3 tint = irradiance * energyBalance;
    mat.baseColorFactor.x *= tint.x;
    mat.baseColorFactor.y *= tint.y;
    mat.baseColorFactor.z *= tint.z;
    mat.unlit = true;
    const std::size_t stripped = clearUnlitMaterialAuxTextures(mat);
    if (outStrippedAuxCount) *outStrippedAuxCount += stripped;
    mat.name += "_dist_unlit";
    return mat;
}

inline void promoteDistantStaticOpaqueObjectsToUnlit(
    mgfx::scene::Scene& staticScene,
    std::vector<Room03BDomainId>& matDomains,
    const mgfx::math::vec3& irradiance,
    float distanceThresholdMeters,
    Room03BUnifiedPartitionStats& stats) {
    std::vector<mgfx::math::BoundingSphere> meshSpheres(staticScene.meshes.size());
    for (std::size_t mi = 0; mi < staticScene.meshes.size(); ++mi) {
        meshSpheres[mi] = computeMeshLocalBoundingSphere(staticScene.meshes[mi]);
    }

    std::unordered_map<mgfx::scene::MaterialIndex, mgfx::scene::MaterialIndex> promotedCloneMap;
    auto getPromotedMaterial = [&](mgfx::scene::MaterialIndex origMid) -> mgfx::scene::MaterialIndex {
        const auto it = promotedCloneMap.find(origMid);
        if (it != promotedCloneMap.end()) {
            return it->second;
        }
        const auto& srcMat = staticScene.materials[static_cast<std::size_t>(origMid)];
        if (srcMat.unlit || srcMat.analyticUnlitGuides ||
            srcMat.alphaMode != mgfx::scene::AlphaMode::Opaque) {
            promotedCloneMap.emplace(origMid, origMid);
            return origMid;
        }
        const auto newMid = static_cast<mgfx::scene::MaterialIndex>(staticScene.materials.size());
        staticScene.materials.push_back(
            makePromotedDistanceUnlitMaterial(srcMat, irradiance, &stats.auxTexturesStripped));
        matDomains.push_back(matDomains[static_cast<std::size_t>(origMid)]);
        promotedCloneMap.emplace(origMid, newMid);
        return newMid;
    };

    const std::size_t initialObjectCount = staticScene.objects.size();
    std::vector<mgfx::scene::SceneObject> newSplitObjects;

    for (std::size_t oi = 0; oi < initialObjectCount; ++oi) {
        auto& obj = staticScene.objects[oi];
        if (obj.mesh < 0 || static_cast<std::size_t>(obj.mesh) >= staticScene.meshes.size() ||
            obj.material < 0 || static_cast<std::size_t>(obj.material) >= staticScene.materials.size()) {
            continue;
        }
        if (obj.windSway || obj.hasSkinning) {
            continue;
        }
        const auto& mat = staticScene.materials[static_cast<std::size_t>(obj.material)];
        if (mat.unlit || mat.analyticUnlitGuides ||
            mat.alphaMode != mgfx::scene::AlphaMode::Opaque) {
            continue;
        }

        const auto& localSphere = meshSpheres[static_cast<std::size_t>(obj.mesh)];

        if (!obj.instanceAttributes.empty()) {
            std::vector<std::size_t> nearIdx;
            std::vector<std::size_t> farIdx;
            nearIdx.reserve(obj.instanceAttributes.size());
            farIdx.reserve(obj.instanceAttributes.size());
            for (std::size_t k = 0; k < obj.instanceAttributes.size(); ++k) {
                const mgfx::math::mat4 instModel = obj.transform * obj.instanceAttributes[k].model;
                const float d = computeWorldMinCourtHorizontalDistanceXZ(localSphere, instModel);
                if (d > distanceThresholdMeters) {
                    farIdx.push_back(k);
                } else {
                    nearIdx.push_back(k);
                }
            }
            stats.preservedNearInstances += nearIdx.size();
            stats.promotedFarInstances += farIdx.size();
            if (nearIdx.empty()) {
                obj.material = getPromotedMaterial(obj.material);
                obj.castShadows = false;
                ++stats.promotedFarObjects;
            } else if (farIdx.empty()) {
                ++stats.preservedNearObjects;
            } else {
                mgfx::scene::SceneObject farObj = obj;
                farObj.name += "_distant_unlit";
                farObj.material = getPromotedMaterial(obj.material);
                farObj.castShadows = false;
                farObj.instanceAttributes.clear();
                farObj.instanceAttributes.reserve(farIdx.size());
                for (const std::size_t k : farIdx) {
                    farObj.instanceAttributes.push_back(obj.instanceAttributes[k]);
                }

                std::vector<mgfx::scene::InstanceData> keptNear;
                keptNear.reserve(nearIdx.size());
                for (const std::size_t k : nearIdx) {
                    keptNear.push_back(obj.instanceAttributes[k]);
                }
                obj.instanceAttributes = std::move(keptNear);
                newSplitObjects.push_back(std::move(farObj));
                ++stats.preservedNearObjects;
                ++stats.promotedFarObjects;
            }
            continue;
        }

        if (!obj.instanceTransforms.empty()) {
            std::vector<std::size_t> nearIdx;
            std::vector<std::size_t> farIdx;
            nearIdx.reserve(obj.instanceTransforms.size());
            farIdx.reserve(obj.instanceTransforms.size());
            for (std::size_t k = 0; k < obj.instanceTransforms.size(); ++k) {
                const mgfx::math::mat4 instModel = obj.transform * obj.instanceTransforms[k];
                const float d = computeWorldMinCourtHorizontalDistanceXZ(localSphere, instModel);
                if (d > distanceThresholdMeters) {
                    farIdx.push_back(k);
                } else {
                    nearIdx.push_back(k);
                }
            }
            stats.preservedNearInstances += nearIdx.size();
            stats.promotedFarInstances += farIdx.size();
            if (nearIdx.empty()) {
                obj.material = getPromotedMaterial(obj.material);
                obj.castShadows = false;
                ++stats.promotedFarObjects;
            } else if (farIdx.empty()) {
                ++stats.preservedNearObjects;
            } else {
                const bool hasTints = obj.instanceTints.size() == obj.instanceTransforms.size();
                const bool hasOverrides =
                    obj.instancePbrOverrides.size() == obj.instanceTransforms.size();

                mgfx::scene::SceneObject farObj = obj;
                farObj.name += "_distant_unlit";
                farObj.material = getPromotedMaterial(obj.material);
                farObj.castShadows = false;
                farObj.instanceTransforms.clear();
                farObj.instanceTints.clear();
                farObj.instancePbrOverrides.clear();
                farObj.instanceTransforms.reserve(farIdx.size());
                for (const std::size_t k : farIdx) {
                    farObj.instanceTransforms.push_back(obj.instanceTransforms[k]);
                    if (hasTints) farObj.instanceTints.push_back(obj.instanceTints[k]);
                    if (hasOverrides) farObj.instancePbrOverrides.push_back(obj.instancePbrOverrides[k]);
                }

                std::vector<mgfx::math::mat4> nearTransforms;
                std::vector<mgfx::math::vec4> nearTints;
                std::vector<mgfx::math::vec4> nearOverrides;
                nearTransforms.reserve(nearIdx.size());
                for (const std::size_t k : nearIdx) {
                    nearTransforms.push_back(obj.instanceTransforms[k]);
                    if (hasTints) nearTints.push_back(obj.instanceTints[k]);
                    if (hasOverrides) nearOverrides.push_back(obj.instancePbrOverrides[k]);
                }
                obj.instanceTransforms = std::move(nearTransforms);
                if (hasTints) obj.instanceTints = std::move(nearTints);
                if (hasOverrides) obj.instancePbrOverrides = std::move(nearOverrides);
                newSplitObjects.push_back(std::move(farObj));
                ++stats.preservedNearObjects;
                ++stats.promotedFarObjects;
            }
            continue;
        }

        const float minDistXZ =
            computeWorldMinCourtHorizontalDistanceXZ(localSphere, obj.transform);
        if (minDistXZ > distanceThresholdMeters) {
            obj.material = getPromotedMaterial(obj.material);
            obj.castShadows = false;
            ++stats.promotedFarObjects;
            ++stats.promotedFarInstances;
        } else {
            ++stats.preservedNearObjects;
            ++stats.preservedNearInstances;
        }
    }

    for (auto& splitObj : newSplitObjects) {
        staticScene.objects.push_back(std::move(splitObj));
    }
}

inline std::size_t separateUnlitSharedBaseColorTextures(
    mgfx::scene::Scene& scene,
    std::vector<Room03BDomainId>& texDomains,
    const std::vector<Room03BDomainId>& matDomains) {
    if (scene.textures.empty() || scene.materials.empty()) {
        return 0u;
    }
    std::vector<std::uint8_t> usedByPbr(scene.textures.size(), 0u);
    std::vector<std::uint8_t> usedByUnlit(scene.textures.size(), 0u);
    std::vector<std::uint8_t> matReferenced(scene.materials.size(), 0u);
    for (const auto& obj : scene.objects) {
        if (obj.material >= 0 &&
            static_cast<std::size_t>(obj.material) < scene.materials.size()) {
            matReferenced[static_cast<std::size_t>(obj.material)] = 1u;
        }
    }

    auto markSlot = [&](mgfx::scene::TextureIndex tid, bool unlit) {
        if (tid < 0 || static_cast<std::size_t>(tid) >= scene.textures.size()) return;
        if (unlit) {
            usedByUnlit[static_cast<std::size_t>(tid)] = 1u;
        } else {
            usedByPbr[static_cast<std::size_t>(tid)] = 1u;
        }
    };

    for (std::size_t mi = 0; mi < scene.materials.size(); ++mi) {
        if (!matReferenced[mi]) continue;
        const auto& md = scene.materials[mi];
        if (md.analyticUnlitGuides) continue;
        markSlot(md.baseColor, md.unlit);
        markSlot(md.metallicRoughness, md.unlit);
        markSlot(md.normal, md.unlit);
        markSlot(md.occlusion, md.unlit);
        markSlot(md.emissive, md.unlit);
    }

    // DomainTextureArrayPlanner assigns one texClaimedGroup per TextureIndex; cloning
    // a shared baseColor TextureSource lets CorePbr (<=9m) and OpaqueUnlitTextured (>9m)
    // each coalesce into their respective VK_IMAGE_VIEW_TYPE_2D_ARRAY groups cleanly.
    std::unordered_map<mgfx::scene::TextureIndex, mgfx::scene::TextureIndex> unlitTexClone;
    std::size_t clonedCount = 0u;
    for (std::size_t mi = 0; mi < scene.materials.size(); ++mi) {
        if (!matReferenced[mi]) continue;
        auto& md = scene.materials[mi];
        if (!md.unlit || md.analyticUnlitGuides || md.baseColor == mgfx::scene::kNoTexture) {
            continue;
        }
        const auto u = static_cast<std::size_t>(md.baseColor);
        if (u >= usedByPbr.size() || !usedByPbr[u] || !usedByUnlit[u]) {
            continue;
        }
        auto it = unlitTexClone.find(md.baseColor);
        if (it == unlitTexClone.end()) {
            const auto newTid = static_cast<mgfx::scene::TextureIndex>(scene.textures.size());
            scene.textures.push_back(scene.textures[u]);
            const Room03BDomainId dom =
                (mi < matDomains.size()) ? matDomains[mi] : texDomains[u];
            texDomains.push_back(dom);
            it = unlitTexClone.emplace(md.baseColor, newTid).first;
            ++clonedCount;
        }
        md.baseColor = it->second;
    }
    return clonedCount;
}

inline void garbageCollectStaticSceneResources(
    mgfx::scene::Scene& scene,
    std::vector<Room03BDomainId>& matDomains,
    std::vector<Room03BDomainId>& texDomains,
    std::size_t* outStrippedAuxCount = nullptr) {
    std::vector<std::uint8_t> usedMesh(scene.meshes.size(), 0u);
    std::vector<std::uint8_t> usedMat(scene.materials.size(), 0u);
    for (const auto& obj : scene.objects) {
        if (obj.mesh >= 0 && static_cast<std::size_t>(obj.mesh) < scene.meshes.size()) {
            usedMesh[static_cast<std::size_t>(obj.mesh)] = 1u;
        }
        if (obj.material >= 0 && static_cast<std::size_t>(obj.material) < scene.materials.size()) {
            usedMat[static_cast<std::size_t>(obj.material)] = 1u;
        }
    }

    std::vector<mgfx::scene::MeshIndex> meshRemap(scene.meshes.size(), mgfx::scene::kInvalidIndex);
    std::vector<mgfx::scene::MeshData> keptMeshes;
    keptMeshes.reserve(scene.meshes.size());
    for (std::size_t i = 0; i < scene.meshes.size(); ++i) {
        if (!usedMesh[i]) continue;
        meshRemap[i] = static_cast<mgfx::scene::MeshIndex>(keptMeshes.size());
        keptMeshes.push_back(std::move(scene.meshes[i]));
    }
    scene.meshes = std::move(keptMeshes);

    std::vector<mgfx::scene::MaterialIndex> matRemap(
        scene.materials.size(), mgfx::scene::kInvalidIndex);
    std::vector<mgfx::scene::MaterialDef> keptMaterials;
    std::vector<Room03BDomainId> keptMatDomains;
    keptMaterials.reserve(scene.materials.size());
    keptMatDomains.reserve(scene.materials.size());
    for (std::size_t i = 0; i < scene.materials.size(); ++i) {
        if (!usedMat[i]) continue;
        matRemap[i] = static_cast<mgfx::scene::MaterialIndex>(keptMaterials.size());
        auto mat = std::move(scene.materials[i]);
        const std::size_t stripped = clearUnlitMaterialAuxTextures(mat);
        if (outStrippedAuxCount) *outStrippedAuxCount += stripped;
        keptMaterials.push_back(std::move(mat));
        if (i < matDomains.size()) keptMatDomains.push_back(matDomains[i]);
    }
    scene.materials = std::move(keptMaterials);
    if (!matDomains.empty()) matDomains = std::move(keptMatDomains);

    for (auto& obj : scene.objects) {
        if (obj.mesh >= 0 && static_cast<std::size_t>(obj.mesh) < meshRemap.size()) {
            obj.mesh = meshRemap[static_cast<std::size_t>(obj.mesh)];
        }
        if (obj.material >= 0 && static_cast<std::size_t>(obj.material) < matRemap.size()) {
            obj.material = matRemap[static_cast<std::size_t>(obj.material)];
        }
    }

    std::vector<std::uint8_t> usedTex(scene.textures.size(), 0u);
    auto visitMatTex = [&](mgfx::scene::MaterialDef& mat, auto&& fn) {
        fn(mat.baseColor);
        fn(mat.metallicRoughness);
        fn(mat.normal);
        fn(mat.occlusion);
        fn(mat.emissive);
        fn(mat.transmissionTex);
        fn(mat.specularTex);
        fn(mat.specularColorTex);
        fn(mat.thicknessTex);
        fn(mat.iridescenceTex);
        fn(mat.iridescenceThicknessTex);
        fn(mat.sheenColorTex);
        fn(mat.sheenRoughnessTex);
        fn(mat.clearcoatTex);
        fn(mat.clearcoatRoughnessTex);
        fn(mat.clearcoatNormalTex);
        fn(mat.anisotropyTex);
    };
    for (auto& mat : scene.materials) {
        visitMatTex(mat, [&](mgfx::scene::TextureIndex tid) {
            if (tid >= 0 && static_cast<std::size_t>(tid) < usedTex.size()) {
                usedTex[static_cast<std::size_t>(tid)] = 1u;
            }
        });
    }

    std::vector<mgfx::scene::TextureIndex> texRemap(
        scene.textures.size(), mgfx::scene::kNoTexture);
    std::vector<mgfx::scene::TextureSource> keptTextures;
    std::vector<Room03BDomainId> keptTexDomains;
    keptTextures.reserve(scene.textures.size());
    keptTexDomains.reserve(scene.textures.size());
    for (std::size_t i = 0; i < scene.textures.size(); ++i) {
        if (!usedTex[i]) continue;
        texRemap[i] = static_cast<mgfx::scene::TextureIndex>(keptTextures.size());
        keptTextures.push_back(std::move(scene.textures[i]));
        if (i < texDomains.size()) keptTexDomains.push_back(texDomains[i]);
    }
    scene.textures = std::move(keptTextures);
    if (!texDomains.empty()) texDomains = std::move(keptTexDomains);

    for (auto& mat : scene.materials) {
        visitMatTex(mat, [&](mgfx::scene::TextureIndex& tid) {
            if (tid >= 0 && static_cast<std::size_t>(tid) < texRemap.size()) {
                tid = texRemap[static_cast<std::size_t>(tid)];
            } else {
                tid = mgfx::scene::kNoTexture;
            }
        });
    }
}

inline void appendSubSceneIntoUnifiedScene(
    mgfx::scene::Scene& dst,
    const mgfx::scene::Scene& srcSub,
    Room03BDomainId domainId,
    std::vector<Room03BDomainId>* dstMatDomains = nullptr,
    std::vector<Room03BDomainId>* dstTexDomains = nullptr) {
    if (srcSub.objects.empty()) {
        return;
    }
    const auto texBase = static_cast<mgfx::scene::TextureIndex>(dst.textures.size());
    for (const auto& tex : srcSub.textures) {
        dst.textures.push_back(tex);
        if (dstTexDomains) dstTexDomains->push_back(domainId);
    }
    const auto shiftTex = [texBase](mgfx::scene::TextureIndex tid) {
        return (tid >= 0) ? (tid + texBase) : mgfx::scene::kNoTexture;
    };

    const auto matBase = static_cast<mgfx::scene::MaterialIndex>(dst.materials.size());
    for (auto mat : srcSub.materials) {
        mat.baseColor               = shiftTex(mat.baseColor);
        mat.metallicRoughness       = shiftTex(mat.metallicRoughness);
        mat.normal                  = shiftTex(mat.normal);
        mat.occlusion               = shiftTex(mat.occlusion);
        mat.emissive                = shiftTex(mat.emissive);
        mat.transmissionTex         = shiftTex(mat.transmissionTex);
        mat.specularTex             = shiftTex(mat.specularTex);
        mat.specularColorTex        = shiftTex(mat.specularColorTex);
        mat.thicknessTex            = shiftTex(mat.thicknessTex);
        mat.iridescenceTex          = shiftTex(mat.iridescenceTex);
        mat.iridescenceThicknessTex = shiftTex(mat.iridescenceThicknessTex);
        mat.sheenColorTex           = shiftTex(mat.sheenColorTex);
        mat.sheenRoughnessTex       = shiftTex(mat.sheenRoughnessTex);
        mat.clearcoatTex            = shiftTex(mat.clearcoatTex);
        mat.clearcoatRoughnessTex   = shiftTex(mat.clearcoatRoughnessTex);
        mat.clearcoatNormalTex      = shiftTex(mat.clearcoatNormalTex);
        mat.anisotropyTex           = shiftTex(mat.anisotropyTex);
        dst.materials.push_back(std::move(mat));
        if (dstMatDomains) dstMatDomains->push_back(domainId);
    }

    const auto meshBase = static_cast<mgfx::scene::MeshIndex>(dst.meshes.size());
    for (const auto& mesh : srcSub.meshes) {
        dst.meshes.push_back(mesh);
    }

    for (auto obj : srcSub.objects) {
        if (obj.mesh >= 0) obj.mesh += meshBase;
        if (obj.material >= 0) obj.material += matBase;
        dst.objects.push_back(std::move(obj));
    }
}

[[nodiscard]] inline Room03BMergedStaticPlan buildRoom03BUnifiedMergedScenes(
    const mgfx::procedural2B::CompiledWorld& floorWorld,
    const mgfx::procedural2B::CompiledWorld& archWorld,
    const mgfx::procedural2B::CompiledWorld& gardenWorld,
    std::array<Room03BPendingLivingGroup, 4>& livingBuckets,
    bool allowDistanceTierUnlit,
    float distanceThresholdMeters = 9.0f,
    const std::string& uriPrefix = "procedural2B://room03b") {
    constexpr auto kOptPolicy = mgfx::scene::SceneOptimizationPolicy::spatialDirectDefault();
    Room03BMergedStaticPlan plan{};
    plan.staticScene.sourcePath = uriPrefix + "#unified_static";
    plan.staticScene.sourceFormat = "procedural2B";
    plan.staticScene.applyOptimizationPolicy(kOptPolicy);

    plan.windScene.sourcePath = uriPrefix + "#unified_wind";
    plan.windScene.sourceFormat = "procedural2B";
    plan.windScene.applyOptimizationPolicy(kOptPolicy);

    struct DomainInput {
        const char* label;
        Room03BDomainId id;
        const mgfx::procedural2B::CompiledWorld& world;
    };
    const std::array<DomainInput, 3> domains = {{
        {"floor", Room03BDomainId::Floor, floorWorld},
        {"architecture", Room03BDomainId::Architecture, archWorld},
        {"garden", Room03BDomainId::Garden, gardenWorld},
    }};

    for (const auto& dom : domains) {
        if (!dom.world.receipt.sceneValidationPassed) {
            throw std::runtime_error(
                std::string("Room03B domain failed CPU validation: ") + dom.label);
        }

        std::unordered_set<std::size_t> livingIndices;
        for (const auto& lb : dom.world.livingObjects) {
            livingIndices.insert(lb.objectIndex);
        }

        std::vector<std::size_t> staticObjIndices;
        std::vector<std::size_t> windObjIndices;
        for (std::size_t i = 0; i < dom.world.scene.objects.size(); ++i) {
            if (livingIndices.contains(i)) continue;
            const auto& obj = dom.world.scene.objects[i];
            if (obj.mesh < 0 || static_cast<std::size_t>(obj.mesh) >= dom.world.scene.meshes.size() ||
                obj.material < 0 ||
                static_cast<std::size_t>(obj.material) >= dom.world.scene.materials.size()) {
                continue;
            }
            const auto& mat = dom.world.scene.materials[static_cast<std::size_t>(obj.material)];
            if (obj.windSway || mat.alphaMode != mgfx::scene::AlphaMode::Opaque || obj.hasSkinning) {
                windObjIndices.push_back(i);
            } else {
                staticObjIndices.push_back(i);
            }
        }

        // Preserve floor -> architecture -> garden Early-Z / LRZ order in the merged static scene.
        if (!staticObjIndices.empty()) {
            auto subStatic = extractCompactedSubScene(
                dom.world.scene, staticObjIndices, std::string("#") + dom.label + "_static");
            appendSubSceneIntoUnifiedScene(
                plan.staticScene, subStatic, dom.id,
                &plan.staticMaterialDomains, &plan.staticTextureDomains);
        }
        if (!windObjIndices.empty()) {
            auto subWind = extractCompactedSubScene(
                dom.world.scene, windObjIndices, std::string("#") + dom.label + "_wind");
            appendSubSceneIntoUnifiedScene(plan.windScene, subWind, dom.id);
        }

        // Preserve cross-domain living L3 buckets.
        for (const auto& lb : dom.world.livingObjects) {
            if (lb.objectIndex >= dom.world.scene.objects.size()) continue;
            const std::size_t bucket = lb.channel.phaseGroup % livingBuckets.size();
            const std::size_t singleIdx[1] = {lb.objectIndex};
            auto extracted = extractCompactedSubScene(
                dom.world.scene, singleIdx, "#living_tmp");
            if (extracted.objects.empty()) continue;

            auto& dstGroup = livingBuckets[bucket];
            if (!dstGroup.populated) {
                dstGroup.subScene.sourcePath =
                    uriPrefix + "#living_phase_" + std::to_string(bucket);
                dstGroup.subScene.preferCompactRigidVertices = kOptPolicy.preferCompactRigidVertices;
                dstGroup.subScene.preferDomainArrayCoalescing = kOptPolicy.preferDomainArrayCoalescing;
                dstGroup.channel = lb.channel;
                dstGroup.populated = true;
            }
            appendSubSceneIntoUnifiedScene(dstGroup.subScene, extracted, dom.id);
        }
    }

    plan.stats.staticMaterialsBefore = plan.staticScene.materials.size();
    plan.stats.staticTexturesBefore = plan.staticScene.textures.size();

    if (allowDistanceTierUnlit) {
        const std::optional<mgfx::pbr::Atmosphere> atmo =
            archWorld.scene.atmosphereAuthored
                ? std::optional<mgfx::pbr::Atmosphere>(archWorld.scene.atmosphere)
                : std::nullopt;
        const mgfx::math::vec3 irradiance =
            computeDistanceTierUnlitIrradiance(archWorld.scene.lights, atmo);
        promoteDistantStaticOpaqueObjectsToUnlit(
            plan.staticScene,
            plan.staticMaterialDomains,
            irradiance,
            distanceThresholdMeters,
            plan.stats);
    }

    for (auto& mat : plan.staticScene.materials) {
        plan.stats.auxTexturesStripped += clearUnlitMaterialAuxTextures(mat);
    }
    plan.stats.duplicatedMixedTextures = separateUnlitSharedBaseColorTextures(
        plan.staticScene, plan.staticTextureDomains, plan.staticMaterialDomains);

    garbageCollectStaticSceneResources(
        plan.staticScene,
        plan.staticMaterialDomains,
        plan.staticTextureDomains,
        &plan.stats.auxTexturesStripped);

    std::vector<Room03BDomainId> windUnusedMatDom;
    std::vector<Room03BDomainId> windUnusedTexDom;
    garbageCollectStaticSceneResources(plan.windScene, windUnusedMatDom, windUnusedTexDom);

    plan.staticScene.applyOptimizationPolicy(kOptPolicy);
    plan.windScene.applyOptimizationPolicy(kOptPolicy);

    plan.stats.staticMaterialsAfter = plan.staticScene.materials.size();
    plan.stats.staticTexturesAfter = plan.staticScene.textures.size();
    for (const auto& mat : plan.staticScene.materials) {
        if (mat.unlit) {
            ++plan.stats.unlitMaterialsAfter;
        } else {
            ++plan.stats.pbrMaterialsAfter;
        }
    }
    return plan;
}

[[nodiscard]] inline Room03BDomainProvenanceSlice extractDomainProvenanceSlice(
    const mgfx::scene::SceneHandle& staticHandle,
    const std::vector<Room03BDomainId>& matDomains,
    const std::vector<Room03BDomainId>& texDomains,
    Room03BDomainId targetDomain) {
    Room03BDomainProvenanceSlice slice{};
    slice.textureSampling = mgfx::scene::TextureSamplingFacts::begin();
    const auto* srcMatTex = staticHandle.materialTextureAssignments.get();
    const auto* srcContent = staticHandle.textureContent.get();

    auto dstMatTex = std::make_shared<mgfx::scene::MaterialTextureAssignments>();
    auto dstContent = std::make_shared<mgfx::scene::TextureContentFacts>();
    dstMatTex->known = (srcMatTex != nullptr) && srcMatTex->known;
    dstContent->known = (srcContent != nullptr) && srcContent->known;
    if (!dstMatTex->known) {
        slice.textureSampling.known = false;
    }

    std::vector<std::int32_t> texToLocal(texDomains.size(), -1);
    for (std::size_t tid = 0; tid < texDomains.size(); ++tid) {
        if (texDomains[tid] != targetDomain) continue;
        const auto localIdx = static_cast<std::int32_t>(dstMatTex->textures.size());
        texToLocal[tid] = localIdx;

        if (dstMatTex->known && tid < srcMatTex->textures.size()) {
            const auto& tk = srcMatTex->textures[tid];
            dstMatTex->textures.push_back(tk);
            slice.textureSampling.observe(&tk.sampler, tk.format, tk.mipLevels);
        }
        if (dstContent->known && tid < srcContent->textures.size()) {
            dstContent->textures.push_back(srcContent->textures[tid]);
        }
    }
    dstMatTex->textureSlots = dstMatTex->textures.size();
    dstContent->textureSlots = dstContent->textures.size();

    if (dstMatTex->known) {
        for (std::size_t mid = 0; mid < matDomains.size(); ++mid) {
            if (matDomains[mid] != targetDomain) continue;
            if (mid >= srcMatTex->materials.size()) continue;
            auto remapped = srcMatTex->materials[mid];
            for (std::int32_t& b : remapped) {
                if (b >= 0 && static_cast<std::size_t>(b) < texToLocal.size()) {
                    b = texToLocal[static_cast<std::size_t>(b)];
                } else {
                    b = -1;
                }
            }
            dstMatTex->materials.push_back(remapped);
        }
        dstMatTex->materialSlots = dstMatTex->materials.size();
    }
    slice.materialTextureAssignments = std::move(dstMatTex);
    slice.textureContent = std::move(dstContent);
    return slice;
}

}  // namespace mdojo::procedural2B
