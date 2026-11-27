#include "StaticBatchZoner.h"
#include "AdoptionJobWindow.h"
#include "SceneInstanceSelection.h"
#include "TextureAdoptionPlan.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "mgfx/math/AffineSphereTransform.h"
#include "mgfx/math/Bounds.h"
#include "mgfx/core/TaskGraph.h"
#include "mgfx/scene/DynamicInstance.h"
#include "mgfx/scene/SceneReplayData.h"
#include "mgfx/vk/AsyncUploader.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Mesh.h"

namespace mgfx::scene_adopt {

void prepareCandidateMeshes(
    const scene::Scene& source,
    vk::Context& ctx,
    core::TaskGraph& taskGraph,
    vk::AsyncUploader& uploader,
    scene::SceneHandle& handle,
    AdoptionJobWindow& uploadJobs,
    bool allowRigid32Vertices,
    std::vector<BufferAcquire>* bufferAcquires) {
    const auto* sourceMeshes = &source.meshes;
    vk::AsyncUploader* uploaderPtr = &uploader;

    std::vector<std::uint8_t> meshRigid32Eligible;
    std::vector<std::uint8_t> meshReferenced;
    const bool evaluateRigid32 = allowRigid32Vertices && source.skins.empty();
    if (evaluateRigid32) {
        meshRigid32Eligible.assign(source.meshes.size(), 1u);
        meshReferenced.assign(source.meshes.size(), 0u);
        for (const auto& o : source.objects) {
            if (o.mesh < 0 || static_cast<std::size_t>(o.mesh) >= source.meshes.size()) {
                continue;
            }
            const auto mi = static_cast<std::size_t>(o.mesh);
            meshReferenced[mi] = 1u;
            if (o.hasSkinning || o.numJoints > 0 ||
                o.material < 0 ||
                static_cast<std::size_t>(o.material) >= source.materials.size()) {
                meshRigid32Eligible[mi] = 0u;
                continue;
            }
            const auto& mat = source.materials[static_cast<std::size_t>(o.material)];
            if (mat.analyticUnlitGuides ||
                mat.alphaMode == scene::AlphaMode::Blend ||
                mat.transmission > 0.0f) {
                meshRigid32Eligible[mi] = 0u;
            }
        }
        for (std::size_t mi = 0; mi < source.meshes.size(); ++mi) {
            if (!meshReferenced[mi] || !meshRigid32Eligible[mi]) {
                meshRigid32Eligible[mi] = 0u;
                continue;
            }
            for (const auto& v : source.meshes[mi].vertices) {
                if (v.joints.x != 0u || v.joints.y != 0u || v.joints.z != 0u || v.joints.w != 0u ||
                    v.weights.x != 0.0f || v.weights.y != 0.0f ||
                    v.weights.z != 0.0f || v.weights.w != 0.0f ||
                    v.color.x < -1.0e-3f || v.color.x > 1.501f ||
                    v.color.y < -1.0e-3f || v.color.y > 1.501f ||
                    v.color.z < -1.0e-3f || v.color.z > 1.501f ||
                    v.color.w < -1.0e-3f || v.color.w > 1.001f) {
                    meshRigid32Eligible[mi] = 0u;
                    break;
                }
            }
        }
    }

    std::shared_ptr<vk::Buffer> sharedRigid32Vbo;
    std::shared_ptr<vk::Buffer> sharedRigid32Ibo;
    std::uint32_t nextSharedRigid32BaseVertex = 0;
    std::uint32_t nextSharedRigid32FirstIndex = 0;
    if (evaluateRigid32) {
        std::size_t eligibleCount = 0;
        std::uint64_t totalVerts = 0;
        std::uint64_t totalIndices = 0;
        bool fitsSharedArena = true;
        for (std::size_t mi = 0; mi < source.meshes.size(); ++mi) {
            if (!meshRigid32Eligible[mi]) continue;
            const auto& mdat = (*sourceMeshes)[mi];
            if (mdat.vertices.empty() || mdat.indices.empty()) continue;
            if (mdat.vertices.size() >
                    static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max()) - totalVerts ||
                mdat.indices.size() >
                    static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()) - totalIndices) {
                fitsSharedArena = false;
                break;
            }
            totalVerts += mdat.vertices.size();
            totalIndices += mdat.indices.size();
            ++eligibleCount;
        }
        if (fitsSharedArena && eligibleCount >= 2u && totalVerts > 0u && totalIndices > 0u) {
            sharedRigid32Vbo = std::make_shared<vk::Buffer>(
                ctx,
                static_cast<VkDeviceSize>(totalVerts * sizeof(vk::RigidVertex32)),
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                vk::BufferLocation::DeviceLocal);
            sharedRigid32Ibo = std::make_shared<vk::Buffer>(
                ctx,
                static_cast<VkDeviceSize>(totalIndices * sizeof(std::uint32_t)),
                VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                vk::BufferLocation::DeviceLocal);
        }
    }

    handle.meshes.reserve(source.meshes.size());
    for (std::size_t i = 0; i < source.meshes.size(); ++i) {
        const auto& mdat = (*sourceMeshes)[i];
        if (mdat.vertices.empty() || mdat.indices.empty()) {
            handle.meshes.push_back(nullptr);
            continue;
        }

        uploadJobs.waitForRoom();
        std::vector<vk::MeshChunk> vkChunks;
        vkChunks.reserve(mdat.chunks.size());
        for (const auto& sc : mdat.chunks) {
            vkChunks.push_back({sc.firstIndex, sc.indexCount, sc.bounds});
        }

        const bool useRigid32 = evaluateRigid32 && meshRigid32Eligible[i] != 0u;
        std::int32_t sliceBaseVertex = 0;
        std::uint32_t sliceFirstIndex = 0;
        std::unique_ptr<vk::Mesh> mesh;
        if (useRigid32 && sharedRigid32Vbo && sharedRigid32Ibo) {
            sliceBaseVertex = static_cast<std::int32_t>(nextSharedRigid32BaseVertex);
            sliceFirstIndex = nextSharedRigid32FirstIndex;
            nextSharedRigid32BaseVertex += static_cast<std::uint32_t>(mdat.vertices.size());
            nextSharedRigid32FirstIndex += static_cast<std::uint32_t>(mdat.indices.size());
            mesh = std::make_unique<vk::Mesh>(
                ctx,
                sharedRigid32Vbo, sharedRigid32Ibo,
                mdat.vertices.data(), mdat.vertices.size(),
                mdat.indices.data(), mdat.indices.size(),
                sliceBaseVertex, sliceFirstIndex,
                vk::MeshVertexFormat::Rigid32, std::move(vkChunks));
        } else {
            mesh = std::make_unique<vk::Mesh>(
                ctx,
                mdat.vertices.data(), mdat.vertices.size(),
                mdat.indices.data(), mdat.indices.size(),
                useRigid32 ? vk::MeshVertexFormat::Rigid32 : vk::MeshVertexFormat::Canonical,
                true /* async */, std::move(vkChunks));
        }
        const auto vertexBuffer = mesh->vertexBufferLifetime();
        const auto indexBuffer = mesh->indexBufferLifetime();
        if (!vertexBuffer || !indexBuffer) {
            throw std::logic_error("Engine::adopt: candidate mesh must own its upload buffers");
        }
        handle.meshes.push_back(std::move(mesh));

        const VkDeviceSize vboByteOffset = useRigid32
            ? static_cast<VkDeviceSize>(static_cast<std::uint64_t>(sliceBaseVertex) * sizeof(vk::RigidVertex32))
            : VkDeviceSize{0};
        const VkDeviceSize iboByteOffset =
            static_cast<VkDeviceSize>(static_cast<std::uint64_t>(sliceFirstIndex) * sizeof(std::uint32_t));

        const BufferAcquire vertexUpload{
            vertexBuffer, static_cast<std::size_t>(vboByteOffset),
            mdat.vertices.size() * (useRigid32 ? sizeof(vk::RigidVertex32) : sizeof(vk::Vertex)),
            kMeshConsumerStage, kMeshConsumerAccess};
        const BufferAcquire indexUpload{
            indexBuffer, static_cast<std::size_t>(iboByteOffset),
            mdat.indices.size() * sizeof(std::uint32_t),
            kMeshConsumerStage, kMeshConsumerAccess};
        if (bufferAcquires) {
            bufferAcquires->push_back(vertexUpload);
            bufferAcquires->push_back(indexUpload);
        }
        uploadJobs.enqueue(taskGraph,
            [uploaderPtr, i, sourceMeshes, vertexUpload, indexUpload, useRigid32]() {
                const auto& meshData = (*sourceMeshes)[i];
                if (useRigid32) {
                    std::vector<vk::RigidVertex32> packed(meshData.vertices.size());
                    for (std::size_t vi = 0; vi < meshData.vertices.size(); ++vi) {
                        packed[vi] = vk::packRigidVertex32(meshData.vertices[vi]);
                    }
                    uploaderPtr->uploadBuffer(
                        *vertexUpload.buffer, vertexUpload.offset, vertexUpload.size, packed.data(),
                        vertexUpload.dstStageMask, vertexUpload.dstAccessMask);
                } else {
                    uploaderPtr->uploadBuffer(
                        *vertexUpload.buffer, vertexUpload.offset, vertexUpload.size,
                        meshData.vertices.data(), vertexUpload.dstStageMask, vertexUpload.dstAccessMask);
                }
                uploaderPtr->uploadBuffer(
                    *indexUpload.buffer, indexUpload.offset, indexUpload.size, meshData.indices.data(),
                    indexUpload.dstStageMask, indexUpload.dstAccessMask);
            });
    }
}

void buildObjectsAndStaticBatches(
    const scene::Scene& source,
    vk::Context& ctx,
    core::TaskGraph& taskGraph,
    vk::AsyncUploader& uploader,
    bool refractionEnabled,
    std::uint32_t maxCullingDrawsPerFrame,
    scene::SceneHandle& handle,
    AdoptionJobWindow& uploadJobs,
    bool allowAffine64Instances,
    const DomainArrayCoalescingPlan* domainArrayPlan,
    std::vector<BufferAcquire>* bufferAcquires) {
    constexpr std::size_t kMaxStaticInstancesPerBatch = 64;
    constexpr std::size_t kSharedStaticOwner = std::numeric_limits<std::size_t>::max();
    constexpr float kDefaultStaticBatchRadiusScale = 16.0f;
    constexpr float kStaticBatchMinCellSize = 1.0e-3f;
    constexpr float kOptInFineZoneMinCellMeters = 3.5f;
    const bool fineZoneOptIn =
        std::isfinite(source.staticBatchRadiusScale) &&
        source.staticBatchRadiusScale >= 1.0f &&
        source.staticBatchRadiusScale < kDefaultStaticBatchRadiusScale;
    const float batchRadiusScale = fineZoneOptIn
        ? source.staticBatchRadiusScale
        : ((std::isfinite(source.staticBatchRadiusScale) &&
            source.staticBatchRadiusScale >= kDefaultStaticBatchRadiusScale)
               ? source.staticBatchRadiusScale
               : kDefaultStaticBatchRadiusScale);

    struct StaticInstanceBuild {
        vk::InstanceData instance = vk::kIdentityInstance;
        math::BoundingSphere bounds{};
        std::uint64_t sourceOrdinal = 0;
    };

    struct StaticBatchGroupBuild {
        std::uint32_t meshIndex = 0;
        std::uint32_t materialIndex = 0;
        std::size_t owner = kSharedStaticOwner;
        bool windSway = false;
        bool castShadows = true;
        VisibilityPolicy visibility = VisibilityPolicy::Normal;
        std::vector<StaticInstanceBuild> instances;
    };

    struct StaticBatchBuild {
        std::uint32_t meshIndex = 0;
        std::uint32_t materialIndex = 0;
        std::size_t owner = kSharedStaticOwner;
        bool windSway = false;
        bool castShadows = true;
        VisibilityPolicy visibility = VisibilityPolicy::Normal;
        std::vector<vk::InstanceData> instances;
        math::BoundingSphere bounds{};
        bool hasBounds = false;
    };

    struct StaticGroupKey {
        std::uint32_t meshIndex = 0;
        std::uint32_t materialIndex = 0;
        std::size_t owner = kSharedStaticOwner;
        bool windSway = false;
        bool castShadows = true;
        VisibilityPolicy visibility = VisibilityPolicy::Normal;
        bool operator==(const StaticGroupKey&) const noexcept = default;
    };
    struct StaticGroupKeyHash {
        std::size_t operator()(const StaticGroupKey& k) const noexcept {
            std::uint64_t packed =
                (static_cast<std::uint64_t>(k.meshIndex) << 32u) |
                static_cast<std::uint64_t>(k.materialIndex);
            packed ^= (k.windSway ? 0x9e3779b97f4a7c15ULL : 0ULL);
            packed ^= (k.castShadows ? 0x517cc1b727220a95ULL : 0ULL);
            packed ^= (k.visibility == VisibilityPolicy::AlwaysRender ? 0x94d049bb133111ebULL : 0ULL);
            packed ^= static_cast<std::uint64_t>(std::hash<std::size_t>{}(k.owner));
            return static_cast<std::size_t>(packed);
        }
    };

    std::vector<StaticBatchGroupBuild> staticBatchGroups;
    staticBatchGroups.reserve(source.objects.size());
    std::unordered_map<StaticGroupKey, std::size_t, StaticGroupKeyHash> staticGroupByKey;
    staticGroupByKey.reserve(source.objects.size());
    std::uint64_t staticInstanceOrdinal = 0;

    const auto appendStaticInstance = [&](std::size_t meshIndex,
                                          std::size_t materialIndex,
                                          std::size_t owner,
                                          bool windSway,
                                          bool castShadows,
                                          VisibilityPolicy visibility,
                                          const vk::InstanceData& instance) {
        StaticGroupKey key{};
        key.meshIndex = static_cast<std::uint32_t>(meshIndex);
        key.materialIndex = static_cast<std::uint32_t>(materialIndex);
        key.owner = owner;
        key.windSway = windSway;
        key.castShadows = castShadows;
        key.visibility = visibility;

        auto found = staticGroupByKey.find(key);
        if (found == staticGroupByKey.end()) {
            const std::size_t groupIndex = staticBatchGroups.size();
            staticGroupByKey.emplace(key, groupIndex);
            StaticBatchGroupBuild group;
            group.meshIndex = key.meshIndex;
            group.materialIndex = key.materialIndex;
            group.owner = key.owner;
            group.windSway = windSway;
            group.castShadows = castShadows;
            group.visibility = visibility;
            staticBatchGroups.push_back(std::move(group));
            found = staticGroupByKey.find(key);
        }

        auto& group = staticBatchGroups[found->second];
        if (group.instances.size() >=
            static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
            throw std::length_error(
                "Engine::adopt: static instance group exceeds 32-bit draw count");
        }

        StaticInstanceBuild built;
        built.instance = instance;
        // SceneDraw's typed static replay selects plain sway, never gusts.
        built.bounds = math::transformBoundingSphereWithWindSway(
            handle.meshes[meshIndex]->bounds(), instance.model, windSway,
            math::kMaxAdmittedWindSpeed, math::FoliageWindMode::SwayOnly);
        if (!std::isfinite(built.bounds.center.x) ||
            !std::isfinite(built.bounds.center.y) ||
            !std::isfinite(built.bounds.center.z) ||
            !std::isfinite(built.bounds.radius) || built.bounds.radius < 0.0f) {
            throw std::invalid_argument(
                "Engine::adopt: static instance produced invalid aggregate bounds");
        }
        built.sourceOrdinal = staticInstanceOrdinal++;
        group.instances.push_back(std::move(built));
    };

    handle.objects.reserve(source.objects.size());
    for (std::size_t sourceObjectIndex = 0; sourceObjectIndex < source.objects.size();
         ++sourceObjectIndex) {
        const auto& o = source.objects[sourceObjectIndex];
        const auto selection = selectSceneObject(source, o, refractionEnabled);
        if (!isValidVisibilityPolicy(o.visibility))
            throw std::invalid_argument("Engine::adopt: invalid object visibility policy");
        if (!selection.retained) continue;
        const auto mi = static_cast<std::size_t>(o.mesh);
        const auto ai = static_cast<std::size_t>(o.material);
        if (mi >= handle.meshes.size() || !handle.meshes[mi]) continue;

        const auto metaFlagTrue = [&](const char* flagKey) noexcept {
            const auto it = o.metadata.find(flagKey);
            return it != o.metadata.end() && (it->second == "true" || it->second == "1");
        };
        const bool windSway = o.windSway || metaFlagTrue("mgfx:wind_sway");
        const bool castShadows =
            o.castShadows && !source.materials[ai].unlit && !metaFlagTrue("mgfx:no_shadows");

        scene::SceneReplayObject obj;
        obj.sourceObjectIndex = sourceObjectIndex;
        obj.meshIndex     = static_cast<std::uint32_t>(mi);
        obj.materialIndex = static_cast<std::uint32_t>(ai);
        obj.transform     = o.transform;
        obj.baseColorTint = o.baseColorTint;
        obj.windSway      = windSway;
        obj.castShadows   = castShadows;
        obj.visibility    = o.visibility;
        obj.translucent   = selection.translucent;
        obj.hasSkinning   = o.hasSkinning;

        if (selection.staticBatched) {
            obj.staticBatched = true;
            for (std::size_t instIdx = 0; instIdx < selection.instanceCount; ++instIdx) {
                auto instance = scene::makeDynamicInstance(o, instIdx);
                // Preserve the exact legacy single-instance model without a
                // matrix multiply when no explicit instance transform exists.
                instance.model = o.instanceAttributes.empty() && o.instanceTransforms.empty()
                    ? o.transform : o.transform * instance.model;
                instance.baseColorTint = o.baseColorTint * instance.baseColorTint;
                if (!o.instanceAttributes.empty() &&
                    (!std::isfinite(instance.baseColorTint.x) ||
                     !std::isfinite(instance.baseColorTint.y) ||
                     !std::isfinite(instance.baseColorTint.z) ||
                     !std::isfinite(instance.baseColorTint.w))) {
                    throw std::invalid_argument(
                        "Engine::adopt: static instance produced non-finite tint");
                }
                appendStaticInstance(mi, ai,
                                     o.preserveIndividualReplay ? handle.objects.size()
                                                                : kSharedStaticOwner,
                                     windSway, castShadows, o.visibility, instance);
            }
            handle.objects.push_back(std::move(obj));
            continue;
        }

        if (selection.instanceCount != 0) {
            obj.instances.reserve(selection.instanceCount);
            for (std::size_t instIdx = 0; instIdx < selection.instanceCount; ++instIdx) {
                obj.instances.push_back(scene::makeDynamicInstance(o, instIdx));
            }
        }

        handle.objects.push_back(std::move(obj));
    }

    std::vector<StaticBatchBuild> staticBatchBuilds;
    staticBatchBuilds.reserve(staticBatchGroups.size());

    const auto aggregateStaticBounds = [](const auto& instances) {
        math::BoundingSphere aggregate{};
        bool hasBounds = false;
        for (const auto& item : instances) {
            if (!hasBounds) {
                aggregate = item.bounds;
                hasBounds = true;
            } else {
                aggregate = math::mergeBoundingSpheres(aggregate, item.bounds);
            }
        }
        return std::pair{aggregate, hasBounds};
    };

    const auto quantizeCell = [](float coordinate, float cellSize) {
        const double cell = std::floor(
            static_cast<double>(coordinate) / static_cast<double>(cellSize));
        constexpr double kMin =
            static_cast<double>(std::numeric_limits<std::int64_t>::min());
        constexpr double kMax =
            static_cast<double>(std::numeric_limits<std::int64_t>::max());
        if (cell <= kMin) return std::numeric_limits<std::int64_t>::min();
        if (cell >= kMax) return std::numeric_limits<std::int64_t>::max();
        return static_cast<std::int64_t>(cell);
    };

    for (auto& group : staticBatchGroups) {
        if (group.instances.empty()) continue;

        std::vector<float> radii;
        radii.reserve(group.instances.size());
        for (const auto& item : group.instances) {
            radii.push_back(std::max(item.bounds.radius, kStaticBatchMinCellSize));
        }
        const std::size_t medianIndex = radii.size() / 2u;
        std::nth_element(
            radii.begin(), radii.begin() + static_cast<std::ptrdiff_t>(medianIndex),
            radii.end());
        const float representativeRadius =
            std::max(radii[medianIndex], kStaticBatchMinCellSize);

        const auto [groupBounds, hasGroupBounds] = aggregateStaticBounds(group.instances);
        const float splitThresholdRadius = fineZoneOptIn
            ? std::max(representativeRadius * batchRadiusScale, kOptInFineZoneMinCellMeters * 0.75f)
            : representativeRadius * batchRadiusScale;
        const bool needsSpatialSplit =
            group.instances.size() > kMaxStaticInstancesPerBatch ||
            (group.instances.size() > 1u && hasGroupBounds &&
             groupBounds.radius > splitThresholdRadius);

        if (!needsSpatialSplit) {
            StaticBatchBuild batch;
            batch.meshIndex = group.meshIndex;
            batch.materialIndex = group.materialIndex;
            batch.owner = group.owner;
            batch.windSway = group.windSway;
            batch.castShadows = group.castShadows;
            batch.visibility = group.visibility;
            batch.bounds = groupBounds;
            batch.hasBounds = hasGroupBounds;
            batch.instances.reserve(group.instances.size());
            for (auto& item : group.instances) {
                batch.instances.push_back(std::move(item.instance));
            }
            staticBatchBuilds.push_back(std::move(batch));
            continue;
        }

        const float cellSize = std::max(
            representativeRadius * batchRadiusScale,
            fineZoneOptIn ? kOptInFineZoneMinCellMeters : kStaticBatchMinCellSize);
        struct ZonedStaticInstance {
            StaticInstanceBuild item;
            std::int64_t x = 0;
            std::int64_t y = 0;
            std::int64_t z = 0;
        };
        std::vector<ZonedStaticInstance> zoned;
        zoned.reserve(group.instances.size());
        for (auto& item : group.instances) {
            ZonedStaticInstance zi{};
            zi.x = quantizeCell(item.bounds.center.x, cellSize);
            zi.y = quantizeCell(item.bounds.center.y, cellSize);
            zi.z = quantizeCell(item.bounds.center.z, cellSize);
            zi.item = std::move(item);
            zoned.push_back(std::move(zi));
        }
        std::stable_sort(zoned.begin(), zoned.end(), [](const auto& a, const auto& b) {
            return std::tuple{a.x, a.y, a.z, a.item.sourceOrdinal} <
                   std::tuple{b.x, b.y, b.z, b.item.sourceOrdinal};
        });

        StaticBatchBuild* active = nullptr;
        std::tuple<std::int64_t, std::int64_t, std::int64_t> activeCell{};
        for (auto& entry : zoned) {
            const auto cell = std::tuple{entry.x, entry.y, entry.z};
            const bool openNew = active == nullptr || activeCell != cell ||
                active->instances.size() >= kMaxStaticInstancesPerBatch;
            if (openNew) {
                StaticBatchBuild batch;
                batch.meshIndex = group.meshIndex;
                batch.materialIndex = group.materialIndex;
                batch.owner = group.owner;
                batch.windSway = group.windSway;
                batch.castShadows = group.castShadows;
                batch.visibility = group.visibility;
                staticBatchBuilds.push_back(std::move(batch));
                active = &staticBatchBuilds.back();
                activeCell = cell;
            }

            active->instances.push_back(std::move(entry.item.instance));
            if (!active->hasBounds) {
                active->bounds = entry.item.bounds;
                active->hasBounds = true;
            } else {
                active->bounds = math::mergeBoundingSpheres(
                    active->bounds, entry.item.bounds);
            }
        }
    }

    std::size_t totalStaticInstances = 0;
    for (const auto& batch : staticBatchBuilds) {
        if (batch.instances.size() >
            std::numeric_limits<std::size_t>::max() - totalStaticInstances) {
            throw std::length_error("Engine::adopt: static instance count overflow");
        }
        totalStaticInstances += batch.instances.size();
    }

    if (totalStaticInstances != 0) {
        if (totalStaticInstances >
            std::numeric_limits<std::size_t>::max() / sizeof(vk::InstanceData)) {
            throw std::length_error("Engine::adopt: static instance byte size overflow");
        }

        auto affine64Instances =
            std::make_shared<std::vector<vk::StaticAffineInstance64>>();
        auto standardInstances =
            std::make_shared<std::vector<vk::InstanceData>>();
        handle.staticOpaqueBatches.reserve(staticBatchBuilds.size());

        const bool allowAffine64Candidate =
            allowAffine64Instances && source.skins.empty();
        bool allSharedStaticOwners = true;

        for (const auto& batch : staticBatchBuilds) {
            if (batch.instances.empty()) continue;

            // Only analytic unlit guides require full Vertex96/InstanceData
            // layouts; ordinary and textured unlit batches use Affine64.
            bool batchAffine64 = allowAffine64Candidate;
            if (batchAffine64 && batch.materialIndex < source.materials.size()) {
                const auto& mat = source.materials[batch.materialIndex];
                if (mat.analyticUnlitGuides) {
                    batchAffine64 = false;
                }
            }
            if (batchAffine64) {
                for (const auto& inst : batch.instances) {
                    if (!vk::canPackStaticAffineInstance64(inst)) {
                        batchAffine64 = false;
                        break;
                    }
                }
            }

            std::size_t firstInstance = 0;
            if (batchAffine64) {
                firstInstance = affine64Instances->size();
                if (firstInstance > std::numeric_limits<std::uint32_t>::max() ||
                    batch.instances.size() >
                        static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()) -
                            firstInstance) {
                    throw std::length_error(
                        "Engine::adopt: static affine64 instance range exceeds Vulkan firstInstance ABI");
                }
            } else {
                firstInstance = standardInstances->size();
                if (firstInstance > std::numeric_limits<std::uint32_t>::max() ||
                    batch.instances.size() >
                        static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()) -
                            firstInstance) {
                    throw std::length_error(
                        "Engine::adopt: static instance range exceeds Vulkan firstInstance ABI");
                }
            }

            scene::StaticReplayBatch published;
            published.meshIndex = batch.meshIndex;
            published.materialIndex = batch.materialIndex;
            published.firstInstance = static_cast<std::uint32_t>(firstInstance);
            published.instanceCount = static_cast<std::uint32_t>(batch.instances.size());
            published.bounds = batch.bounds;
            published.affine64 = batchAffine64;
            published.windSway = batch.windSway;
            published.castShadows = batch.castShadows;
            published.visibility = batch.visibility;

            if (batchAffine64) {
                std::uint32_t sliceWord = 0u;
                bool applySliceWord = false;
                if (domainArrayPlan && domainArrayPlan->active() &&
                    batch.materialIndex < domainArrayPlan->materialToGroup.size()) {
                    const std::uint32_t groupIdx =
                        domainArrayPlan->materialToGroup[batch.materialIndex];
                    if (groupIdx != DomainArrayCoalescingPlan::kNotCoalesced) {
                        published.domainArrayMaterialIndex = groupIdx;
                        sliceWord = static_cast<std::uint32_t>(
                            domainArrayPlan->materialToSlice[batch.materialIndex]) & 0xFFFFu;
                        applySliceWord = true;
                    }
                }
                for (const auto& inst : batch.instances) {
                    vk::StaticAffineInstance64 packed =
                        vk::packStaticAffineInstance64(inst);
                    if (applySliceWord) {
                        packed.materialSliceAndFlags =
                            (packed.materialSliceAndFlags & 0xFFFF0000u) | sliceWord;
                    }
                    affine64Instances->push_back(packed);
                }
            } else {
                standardInstances->insert(
                    standardInstances->end(),
                    batch.instances.begin(), batch.instances.end());
            }

            const bool chunkEligibleByRadius =
                !std::isfinite(source.minChunkReplayRadius) ||
                source.minChunkReplayRadius <= 0.0f ||
                (std::isfinite(published.bounds.radius) &&
                 published.bounds.radius >= source.minChunkReplayRadius);
            if (source.preferStaticChunkReplay && maxCullingDrawsPerFrame == 0 &&
                source.animations.empty() && !batch.windSway && batch.instances.size() == 1 &&
                chunkEligibleByRadius) {
                const auto& mesh = *handle.meshes[batch.meshIndex];
                const auto& instance = batch.instances.front();
                const auto& identityPbr = vk::kIdentityInstance.pbrOverride;
                const bool unchangedPbr =
                    instance.pbrOverride.x == identityPbr.x &&
                    instance.pbrOverride.y == identityPbr.y &&
                    instance.pbrOverride.z == identityPbr.z &&
                    instance.pbrOverride.w == identityPbr.w;
                if (unchangedPbr && mesh.chunks().size() > 1 &&
                    mesh.hasCompleteTriangleChunkPartition()) {
                    std::vector<math::BoundingSphere> chunkBounds;
                    chunkBounds.reserve(mesh.chunks().size());
                    const math::AffineSphereTransform boundsTransform(instance.model);
                    for (const auto& chunk : mesh.chunks()) {
                        math::BoundingSphere bound;
                        if (!boundsTransform.tryTransform(chunk.bounds, bound)) {
                            break;
                        }
                        chunkBounds.push_back(bound);
                    }
                    if (chunkBounds.size() == mesh.chunks().size()) {
                        published.chunkBounds = std::move(chunkBounds);
                    }
                }
            }
            if (batch.owner != kSharedStaticOwner) {
                allSharedStaticOwners = false;
                auto& owner = handle.objects[batch.owner];
                if (owner.staticBatchCount == 0) {
                    owner.firstStaticBatch = handle.staticOpaqueBatches.size();
                }
                ++owner.staticBatchCount;
            }
            handle.staticOpaqueBatches.push_back(std::move(published));
        }

        const std::size_t affine64Count = affine64Instances->size();
        const std::size_t standardCount = standardInstances->size();
        constexpr VkDeviceSize kSegmentAlign = 256u;
        const VkDeviceSize affine64Bytes =
            static_cast<VkDeviceSize>(affine64Count) * sizeof(vk::StaticAffineInstance64);
        const VkDeviceSize standardBaseByteOffset =
            (affine64Count != 0u && standardCount != 0u)
                ? ((affine64Bytes + kSegmentAlign - 1u) / kSegmentAlign) * kSegmentAlign
                : VkDeviceSize{0};
        const VkDeviceSize standardBytes =
            static_cast<VkDeviceSize>(standardCount) * sizeof(vk::InstanceData);
        if (standardBaseByteOffset > std::numeric_limits<VkDeviceSize>::max() - standardBytes) {
            throw std::length_error(
                "Engine::adopt: static instance buffer byte size overflow");
        }
        const VkDeviceSize staticInstanceBytes =
            (standardCount != 0u) ? (standardBaseByteOffset + standardBytes) : affine64Bytes;

        if (standardBaseByteOffset != 0u) {
            for (auto& batch : handle.staticOpaqueBatches) {
                if (!batch.affine64) {
                    batch.instanceByteOffset = static_cast<std::uint64_t>(standardBaseByteOffset);
                }
            }
        }

        if (allSharedStaticOwners && source.maxCoalescedBatchRadius > 0.0f) {
            scene::coalesceContiguousStaticBatches(
                handle.staticOpaqueBatches, source.maxCoalescedBatchRadius, true);
        }

        handle.staticInstancesAffine64 = (affine64Count != 0u && standardCount == 0u);
        uploadJobs.waitForRoom();
        handle.staticInstanceBuffer = std::make_shared<vk::Buffer>(
            ctx, staticInstanceBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            vk::BufferLocation::DeviceLocal);
        const std::shared_ptr<vk::Buffer> staticInstanceBuffer = handle.staticInstanceBuffer;
        vk::AsyncUploader* uploaderPtr = &uploader;

        const BufferAcquire affineUpload{
            staticInstanceBuffer, 0, static_cast<std::size_t>(affine64Bytes),
            kMeshConsumerStage, kInstanceConsumerAccess};
        const BufferAcquire standardUpload{
            staticInstanceBuffer, static_cast<std::size_t>(standardBaseByteOffset),
            static_cast<std::size_t>(standardBytes), kMeshConsumerStage, kInstanceConsumerAccess};
        if (bufferAcquires) {
            if (affineUpload.size != 0u) bufferAcquires->push_back(affineUpload);
            if (standardUpload.size != 0u) bufferAcquires->push_back(standardUpload);
        }
        uploadJobs.enqueue(taskGraph,
            [uploaderPtr, affine64Instances, standardInstances, affineUpload, standardUpload]() {
                if (affineUpload.size != 0u) {
                    uploaderPtr->uploadBuffer(
                        *affineUpload.buffer, affineUpload.offset, affineUpload.size,
                        affine64Instances->data(), affineUpload.dstStageMask, affineUpload.dstAccessMask);
                }
                if (standardUpload.size != 0u) {
                    uploaderPtr->uploadBuffer(
                        *standardUpload.buffer, standardUpload.offset, standardUpload.size,
                        standardInstances->data(), standardUpload.dstStageMask, standardUpload.dstAccessMask);
                }
            });
    }
}

} // namespace mgfx::scene_adopt
