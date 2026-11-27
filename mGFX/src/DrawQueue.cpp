#include "mgfx/DrawQueue.h"
#include "mgfx/DigitalPanel.h"
#include "mgfx/IndirectDrawBatches.h"
#include "MeshPass.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/MaterialLibrary.h"
#include "mgfx/math/Bounds.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/scene/SceneDraw.h"
#include "mgfx/scene/StaticSceneDrawCache.h"

#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace mgfx {


namespace {

void requireFiniteTint(const math::vec4& tint) {
    if (!std::isfinite(tint.x) || !std::isfinite(tint.y) ||
        !std::isfinite(tint.z) || !std::isfinite(tint.w)) {
        throw std::invalid_argument("DrawQueue: non-finite baseColorTint");
    }
}

[[nodiscard]] bool finiteVector(const math::vec4& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
}

[[nodiscard]] bool finiteAffine(const math::mat4& model) noexcept {
    for (int column = 0; column < 4; ++column)
        if (!finiteVector(model[column])) return false;
    if (model[0][3] != 0.0f || model[1][3] != 0.0f || model[2][3] != 0.0f || model[3][3] != 1.0f)
        return false;
    const float determinant = glm::determinant(math::mat3(model));
    return std::isfinite(determinant) && determinant != 0.0f;
}

[[nodiscard]] constexpr math::FoliageWindMode foliageWindMode(std::uint32_t flags) noexcept {
    constexpr auto gustFlags = pbr::kFeatureFlagWindSway | pbr::kFeatureFlagWindGust;
    return (flags & gustFlags) == gustFlags
        ? math::FoliageWindMode::Gusts : math::FoliageWindMode::SwayOnly;
}

[[nodiscard]] math::BoundingSphere aggregateInstanceBounds(
    const math::BoundingSphere& meshBounds,
    std::span<const vk::InstanceData> instances,
    bool windSway,
    math::FoliageWindMode mode) noexcept {
    // All records share the same rest-local pivot and admitted wind cap.
    // Union the static spheres first, then add this world-space allowance once.
    math::BoundingSphere aggregate =
        math::transformBoundingSphere(meshBounds, instances.front().model);
    for (std::size_t index = 1; index < instances.size(); ++index) {
        aggregate = math::mergeBoundingSpheres(
            aggregate,
            math::transformBoundingSphere(meshBounds, instances[index].model));
    }
    return windSway ? math::expandBoundingSphereForWindSway(
        aggregate, math::computeFoliageWindRadiusMargin(meshBounds, math::kMaxAdmittedWindSpeed, mode))
        : aggregate;
}

// Precomputed O(N_instances) affine envelope for multi-chunk instanced meshes,
// allowing each sub-mesh chunk to evaluate its conservative group-local
// bounding sphere in O(1) time instead of O(N_chunks * N_instances).
struct InstanceCloudEnvelope {
    math::BoundingSphere meshLocalBounds{};
    math::BoundingSphere meshAggregateBounds{};
    float maxInstanceScale = 1.0f;
};

[[nodiscard]] InstanceCloudEnvelope computeInstanceCloudEnvelope(
    const math::BoundingSphere& meshBounds,
    std::span<const vk::InstanceData> instances) noexcept {
    InstanceCloudEnvelope env{};
    env.meshLocalBounds = meshBounds;
    if (instances.empty()) {
        return env;
    }
    float maxScale = math::linearScaleUpperBound(instances.front().model);
    math::BoundingSphere aggregate =
        math::transformBoundingSphereWithScale(meshBounds, instances.front().model, maxScale);
    for (std::size_t index = 1; index < instances.size(); ++index) {
        const float s = math::linearScaleUpperBound(instances[index].model);
        if (s > maxScale) maxScale = s;
        aggregate = math::mergeBoundingSpheres(
            aggregate,
            math::transformBoundingSphereWithScale(meshBounds, instances[index].model, s));
    }
    env.meshAggregateBounds = aggregate;
    env.maxInstanceScale = maxScale;
    return env;
}

[[nodiscard]] math::BoundingSphere evaluateChunkBoundsFromEnvelope(
    const InstanceCloudEnvelope& env,
    const math::BoundingSphere& chunkBounds) noexcept {
    if (chunkBounds.center == env.meshLocalBounds.center &&
        chunkBounds.radius == env.meshLocalBounds.radius) {
        return env.meshAggregateBounds;
    }
    return math::conservativeChunkEnvelope(
        env.meshLocalBounds, env.meshAggregateBounds, env.maxInstanceScale, chunkBounds);
}

[[nodiscard]] math::BoundingSphere aggregateCompactInstanceBounds(
    const math::BoundingSphere& meshBounds,
    std::span<const vk::CompactInstanceData> instances,
    bool windSway,
    math::FoliageWindMode mode) noexcept {
    const auto toSphere = [&](const vk::CompactInstanceData& instance) {
        return math::transformBoundingSphereUniform(
            meshBounds, math::vec3(instance.posRadius), instance.posRadius.w);
    };

    math::BoundingSphere aggregate = toSphere(instances.front());
    for (std::size_t index = 1; index < instances.size(); ++index) {
        aggregate = math::mergeBoundingSpheres(aggregate, toSphere(instances[index]));
    }
    // Compact scale changes geometry, never the shader's original-Y pivot.
    return windSway ? math::expandBoundingSphereForWindSway(
        aggregate, math::computeFoliageWindRadiusMargin(meshBounds, math::kMaxAdmittedWindSpeed, mode))
        : aggregate;
}

// This word was published with the selected descriptor/UBO backing. Desired
// edits after the first draw cannot change this frame's optical demand.
[[nodiscard]] bool mayUseSceneDepthWater(const MaterialEntry& entry) noexcept {
    return (entry.publishedTextureFlags & pbr::kMaterialFlagSceneDepthWater) != 0u;
}

} // namespace

DrawQueue::DrawQueue(vk::Context& ctx, uint32_t framesInFlight,
                     uint32_t maxInstancesPerFrame, MaterialLibrary* matLib,
                     MeshPass* meshPass, uint32_t maxDrawItemsPerFrame,
                     uint32_t maxTemporalInstancesPerFrame)
    : m_ctx(&ctx), m_matLib(matLib), m_meshPass(meshPass),
      m_drawItemCapacity(maxDrawItemsPerFrame),
      m_maxTemporalInstancesPerFrame(maxTemporalInstancesPerFrame) {
    if (framesInFlight == 0 || maxInstancesPerFrame == 0) {
        throw std::invalid_argument("DrawQueue: frame slots and instance arena must be nonzero");
    }
    m_items.reserve(m_drawItemCapacity);
    m_temporalInstancePoses.reserve(maxTemporalInstancesPerFrame);

    const VkDeviceSize cap = checkedInstanceBytes(
        maxInstancesPerFrame, sizeof(vk::InstanceData));
    m_instanceArenas.resize(framesInFlight);
    for (auto& a : m_instanceArenas) {
        a.buf = std::make_unique<vk::Buffer>(*m_ctx, cap,
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            vk::BufferLocation::HostVisible);
        a.byteOffset = 0;
        a.capacity   = cap;
    }

    m_identityInstanceBuf = std::make_unique<vk::Buffer>(*m_ctx,
        sizeof(vk::InstanceData),
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        vk::BufferLocation::HostVisible);
    const vk::InstanceData id = vk::kIdentityInstance;
    auto* dst = static_cast<vk::InstanceData*>(m_identityInstanceBuf->mapped());
    *dst = id;
}

DrawQueue::~DrawQueue() = default;

void DrawQueue::eraseItems(std::size_t first,std::size_t last) noexcept {
    if (first>last || last>m_items.size()) return;
    m_items.erase(m_items.begin()+first,m_items.begin()+last);
    if (m_temporalInstancePoses.empty()) return;
    // Ranges were appended in draw order. Removing items only shifts surviving
    // ranges toward the beginning, so forward copying is overlap-safe and
    // requires no temporary allocation. Ordinary instance uploads are not
    // rewound: only these CPU-side correspondence records are reclaimed.
    std::size_t next=0;
    for (auto& item:m_items) if (item.temporalInstances) {
        const std::size_t source=item.temporalInstanceFirst;
        if (next!=source)
            for (std::size_t i=0;i<item.instanceCount;++i)
                m_temporalInstancePoses[next+i]=std::move(m_temporalInstancePoses[source+i]);
        item.temporalInstanceFirst=static_cast<std::uint32_t>(next);
        next+=item.instanceCount;
    }
    m_temporalInstancePoses.resize(next);
}

bool DrawQueue::canDrawTemporalInstances(const vk::Mesh& mesh, MaterialHandle material,
        std::span<const vk::InstanceData> instances, std::span<const TemporalObjectId> identities,
        const math::mat4& groupModel, const math::vec4& tint) const noexcept {
    if (!m_matLib || !m_matLib->isLive(material) || mesh.vertexFormat() != vk::MeshVertexFormat::Canonical ||
        mesh.chunks().size() != 1U || instances.empty() || instances.size() != identities.size() ||
        instances.size() > m_maxTemporalInstancesPerFrame ||
        m_temporalInstancePoses.size() > m_maxTemporalInstancesPerFrame - instances.size() ||
        m_currentFrameForArena >= m_instanceArenas.size() || !finiteAffine(groupModel) || !finiteVector(tint))
        return false;
    const auto& arena = m_instanceArenas[m_currentFrameForArena];
    const auto bytes = static_cast<VkDeviceSize>(instances.size()) * sizeof(vk::InstanceData);
    if (arena.byteOffset > arena.capacity || bytes > arena.capacity - arena.byteOffset) return false;
    for (std::size_t i = 0; i < instances.size(); ++i) {
        if (!identities[i].valid() || identities[i].revision == 0U ||
            !finiteAffine(instances[i].model) || !finiteAffine(groupModel * instances[i].model) ||
            !finiteVector(instances[i].baseColorTint) || !finiteVector(instances[i].pbrOverride) ||
            !finiteVector(instances[i].velocity)) return false;
    }
    return true;
}

bool DrawQueue::drawTemporalInstances(const vk::Mesh& mesh, MaterialHandle material,
        std::span<const vk::InstanceData> instances, std::span<const TemporalObjectId> identities,
        const math::mat4& groupModel, const math::vec4& tint, bool doubleSided) {
    if (!canDrawTemporalInstances(mesh, material, instances, identities, groupModel, tint)) return false;
    const auto& materialEntry = m_matLib->getForDraw(material);
    if (materialEntry.alphaTestedShadow || materialEntry.usesSceneRefraction) return false;
    const auto firstItem = m_items.size();
    const auto firstPose = m_temporalInstancePoses.size();
    auto& arena = m_instanceArenas[m_currentFrameForArena];
    const auto oldOffset = arena.byteOffset;
    try {
        for (std::size_t i = 0; i < instances.size(); ++i)
            m_temporalInstancePoses.push_back({identities[i], groupModel * instances[i].model});
        drawInstanced(mesh, material, instances, groupModel, tint, pbr::RenderMode::Full,
                      0U, doubleSided, false, math::vec4(0.0f));
        if (m_items.size() != firstItem + 1U) throw std::logic_error("temporal instance draw did not emit one item");
        m_items.back().temporalInstances = true;
        m_items.back().temporalInstanceFirst = static_cast<std::uint32_t>(firstPose);
        return true;
    } catch (...) {
        rollbackItems(firstItem);
        arena.byteOffset = oldOffset;
        throw;
    }
}

void DrawQueue::drawStaticScene(scene::StaticSceneDrawCache& cache,
                                 const math::mat4& placement,
                                 const math::vec4& baseColorTint,
                                 float emissiveScale) {
    // Validate before either replaying a template or submitting any fallback.
    requireFiniteTint(baseColorTint);
    detail::requireFinite(emissiveScale, "emissiveScale");
    if (emissiveScale < 0.0f) {
        throw std::invalid_argument("DrawFeatures: negative emissiveScale");
    }

    const auto applyDynamicModulation = [&](std::span<Item> targetItems) noexcept {
        const bool applyTint = !(baseColorTint == math::vec4(1.0f));
        if (!applyTint && emissiveScale == 1.0f) return;
        for (auto& item : targetItems) {
            // Match SceneDraw's authored tint × presentation tint, including
            // any individually submitted items on a non-cacheable fallback.
            // Emissive-only animation uses a unit tint, so it needs no color
            // multiplication on each copied draw item. The cold submission
            // and retained template both start with neutral emissive state.
            if (applyTint) item.baseColorTint *= baseColorTint;
            if (emissiveScale != 1.0f) {
                item.featureFlags |= pbr::kFeatureFlagEmissiveScale;
                item.extraData.w = emissiveScale;
            }
        }
    };

    const auto freezeStaticMaterial = [&](MaterialHandle handle) -> const MaterialEntry& {
        if (!m_matLib || !m_matLib->isLive(handle))
            throw std::invalid_argument("DrawQueue: static scene requires live materials");
        const auto& material = m_matLib->getForDraw(handle);
        if (material.alphaMode == pbr::AlphaMode::Blend)
            throw std::invalid_argument("DrawQueue: blended static scene material requires scene re-adoption");
        return material;
    };
    const bool cacheable = cache.m_itemLimit != 0 &&
        scene::StaticSceneDrawCache::finitePlacement(placement);
    bool hit = cacheable && cache.matches(this, placement);
    if (cacheable) {
        // Capacity failures leave the queue and the previous cache untouched.
        admitItems(hit ? cache.m_items.size() : cache.m_itemLimit, 1,
                   "DrawQueue::drawStaticScene");
        // Freeze once per distinct adopted material before copying any cached
        // item. Desired edits after a first draw intentionally remain deferred
        // to the next frame, and the comparison uses the actual frozen facts.
        for (auto& fact : cache.m_materials) {
            const auto& material = freezeStaticMaterial(fact.handle);
            fact.candidate = {
                .doubleSided = material.doubleSided,
                .alphaTestedShadow = material.alphaTestedShadow,
                .usesSceneRefraction = material.usesSceneRefraction,
                .usesSceneDepthWater = mayUseSceneDepthWater(material),
                .executionClass = material.executionClass,
                .hasTerrainLayerBindings = material.hasTerrainLayerBindings,
                .terrainLayersComplete = material.terrainLayersComplete,
                .domainArrayMaterial = material.isDomainArray,
            };
            if (hit && !(fact.candidate == fact.accepted)) hit = false;
        }
    }

    if (hit) {
        // Admit the complete append before publication; the generation's queue
        // reservation prevents insert from allocating. Copies leave the cache
        // untouched when FrameDrawIndex classifies and assigns frame indices.
        // World-bound snapshots remain borrowed from stable generation storage.
        const std::size_t first = m_items.size();
        m_items.insert(m_items.end(), cache.m_items.begin(), cache.m_items.end());
        applyDynamicModulation(std::span<Item>(m_items).subspan(first));
        return;
    }

    if (!cacheable) {
        // The non-cacheable fallback still replays adopted static batches as
        // opaque, so it must not silently submit a newly blended material.
        if (cache.m_source.staticInstanceBuffer) {
            for (const auto& batch : cache.m_source.staticOpaqueBatches) {
                if (batch.meshIndex >= cache.m_source.meshes.size() ||
                    batch.materialIndex >= cache.m_source.materials.size() ||
                    !cache.m_source.meshes[batch.meshIndex] || batch.instanceCount == 0) continue;
                (void)freezeStaticMaterial(cache.m_source.effectiveStaticBatchMaterial(batch));
            }
        }
        cache.invalidate();
        const std::size_t first = m_items.size();
        // Canonical replay is synchronous and invokes no host callbacks, so
        // its instance uploads are a suffix of this frame slot's arena.
        auto& arena = m_instanceArenas[m_currentFrameForArena];
        const auto oldOffset = arena.byteOffset;
        try {
            scene::drawSceneHandle(*this, cache.m_source, placement, baseColorTint, emissiveScale);
        } catch (...) {
            rollbackItems(first);
            arena.byteOffset = oldOffset;
            throw;
        }
        return;
    }

    // Eligible caches count all static batches and chunks at construction.
    // Admit the complete cold submission before any batch can append items,
    // matching the all-or-nothing capacity rule used on a cache hit. Keep the
    // previous key and world bounds authoritative if this preflight rejects.
    admitItems(cache.m_itemLimit, 1, "DrawQueue::drawStaticScene");
    cache.invalidate();
    const std::size_t first = m_items.size();
    try {
        scene::drawSceneHandle(*this, cache.m_source, placement);
    } catch (...) {
        rollbackItems(first);
        throw;
    }
    const std::size_t count = m_items.size() - first;
    const auto submitted = std::span<Item>(m_items).subspan(first);
    if (count == 0 || count > cache.m_itemLimit) {
        applyDynamicModulation(submitted);
        return;
    }

    for (const auto& item : submitted) {
        if (item.translucent || item.hasSkinning || item.isCompact || item.isIndirect ||
            item.dynamicVbo != VK_NULL_HANDLE || item.boundsContainWorldWind ||
            !item.multiDrawPacketEligible ||
            item.instanceBuf != cache.m_source.staticInstanceBuffer->handle()) {
            applyDynamicModulation(submitted);
            return;
        }
    }
    // All eligibility/capacity checks precede publication. Use the same numeric
    // path as ordinary frame classification; unavailable bounds remain fail-open.
    // Re-keying can overwrite snapshots referenced by earlier queued placements:
    // their exact sphere/matrix check then falls back to ordinary preparation.
    math::AffineSphereTransform boundsTransform{};
    for (std::size_t index = 0; index < submitted.size(); ++index) {
        auto& item = submitted[index];
        // Preparing the reusable result must not publish frame classification
        // into either the queued item or the retained submission template.
        Item boundsInput = item;
        boundsInput.staticWorldBounds = nullptr;
        prepareItemWorldBounds(boundsInput, boundsTransform);
        auto& prepared = cache.m_worldBounds[index];
        prepared.m_placement = item.groupModel;
        prepared.m_local = item.bounds;
        prepared.m_world = boundsInput.worldBounds;
        prepared.m_instanceBuffer = item.instanceBuf;
        prepared.m_valid = boundsInput.worldBoundsValid;
        prepared.m_initialized = true;
        item.staticWorldBounds = &prepared;
    }
    static_assert(std::is_nothrow_copy_constructible_v<Item> &&
                  std::is_nothrow_copy_assignable_v<Item>);
    cache.m_items.assign(submitted.begin(), submitted.end());
    for (auto& fact : cache.m_materials) fact.accepted = fact.candidate;
    cache.m_placement = placement;
    cache.m_queue = this;
    cache.m_ready = true;
    applyDynamicModulation(submitted);
}

void DrawQueue::admitItems(std::size_t itemsPerGroup, std::size_t groupCount,
                           const char* caller) const {
    if (itemsPerGroup != 0 &&
        groupCount > std::numeric_limits<std::size_t>::max() / itemsPerGroup) {
        throw std::overflow_error("DrawQueue: whole-call item count overflow");
    }
    const std::size_t requested = itemsPerGroup * groupCount;
    requireDrawCapacity(DrawCapacityStage::SubmissionItems,
                        m_items.size(), m_drawItemCapacity, caller);
    requireDrawCapacity(DrawCapacityStage::SubmissionItems, requested,
                        m_drawItemCapacity - m_items.size(), caller);
    if (m_items.capacity() - m_items.size() < requested) {
        throw std::logic_error("DrawQueue: frame item reservation was lost");
    }
}

VkDeviceSize DrawQueue::checkedInstanceBytes(std::size_t count,
                                            std::size_t stride) {
    if (count > std::numeric_limits<std::uint32_t>::max()) {
        throw std::length_error("DrawQueue: instance count exceeds the 32-bit draw ABI");
    }
    if (count > std::numeric_limits<std::size_t>::max() / stride ||
        count > VK_WHOLE_SIZE / stride) {
        throw std::overflow_error("DrawQueue: instance byte count overflow");
    }
    return static_cast<VkDeviceSize>(count) * stride;
}

DrawQueue::ArenaSlice DrawQueue::allocateInstanceBytes(
        VkDeviceSize bytes, VkDeviceSize alignment, const char* caller) {
    if (bytes == 0) return {};
    if (alignment == 0 || (alignment & (alignment - 1)) != 0) {
        throw std::invalid_argument("DrawQueue: instance arena alignment must be a power of two");
    }

    auto& arena = m_instanceArenas[m_currentFrameForArena];
    const VkDeviceSize mask = alignment - 1;
    if (arena.byteOffset > VK_WHOLE_SIZE - mask) {
        throw std::overflow_error("DrawQueue: instance arena offset overflow");
    }
    const VkDeviceSize alignedOffset = (arena.byteOffset + mask) & ~mask;
    const VkDeviceSize available = alignedOffset <= arena.capacity
        ? arena.capacity - alignedOffset
        : 0;
    requireDrawCapacity(DrawCapacityStage::InstanceBytes, bytes, available, caller);

    ArenaSlice slice{
        static_cast<std::uint8_t*>(arena.buf->mapped()) + alignedOffset,
        alignedOffset};
    arena.byteOffset = alignedOffset + bytes;
    return slice;
}

void DrawQueue::resetPerFrame(uint32_t frameIndex) {
    if (frameIndex >= m_instanceArenas.size()) {
        throw std::out_of_range("DrawQueue frame slot exceeds the generation contract");
    }
    m_currentFrameForArena = frameIndex;
    if(m_frameSerial==std::numeric_limits<std::uint64_t>::max())throw std::overflow_error("draw frame serial exhausted");
    ++m_frameSerial;
    m_instanceArenas[m_currentFrameForArena].byteOffset = 0;
    m_items.clear();
    m_temporalInstancePoses.clear();
    m_digitalPanelFrameSample={};
    m_emissionFrameSample={};
    m_translationCaptureCount=0;
    m_scaleCaptureCount=0;
}
void DrawQueue::updateDigitalPanel(DigitalPanel& panel,std::span<const DigitalPanelCell> cells,
                                  double seconds,float scan,float pulse) {
    if(panel.m_owner!=this)throw std::invalid_argument("digital panel belongs to another generation");
    panel.writeFrame(m_currentFrameForArena,m_frameSerial,cells,seconds,scan,pulse);
}
void DrawQueue::prepareDigitalItems() {
    if(!m_meshPass||!m_meshPass->digitalPanelPipelinesAvailable())return;
    DigitalPanelFrameSample sample;
    // Cache templates deliberately contain no frame-slot descriptor authority.
    // Resolve after replay and before the frame's immutable draw publication.
    for(auto& item:m_items)if(item.executionClass==MaterialExecutionClass::DigitalPanel) {
        if(!digitalPanelDrawSupported(item)||!m_matLib||item.material>=m_matLib->count())
            throw std::invalid_argument("unsupported digital panel draw");
        const auto& panel=m_matLib->get(item.material).digitalPanel;
        if(!panel||panel->m_owner!=this)throw std::invalid_argument("digital panel owner mismatch");
        item.digitalPanelSet=panel->frameSet(m_currentFrameForArena,m_frameSerial);
        if (!sample.add(panel->m_description.contentId,panel->m_sampledSeconds[m_currentFrameForArena]))
            throw std::invalid_argument("duplicate, mixed-time or excessive digital panel draws");
        item.cullingEligible=false;item.multiDrawPacketEligible=false;
    }
    m_digitalPanelFrameSample=sample;
}

void DrawQueue::prepareEmissionItems() {
    EmissionFrameSample sample;
    for(auto& item:m_items)if(item.emissionCaptureId) {
        if(!emissionCaptureDrawSupported(item) || !item.mesh || !item.indexCount ||
           item.instanceBuf==VK_NULL_HANDLE || !m_matLib || item.material>=m_matLib->count())
            throw std::invalid_argument("unsupported captured emission draw");
        const float gain=(item.featureFlags & pbr::kFeatureFlagEmissiveScale)?item.extraData.w:1.f;
        EmissionPathTravelSample travel{};
        if (item.featureFlags & pbr::kFeatureFlagPathTravel) {
            // Read the actual shader payload after queue resolution. A recipe
            // prediction is not evidence of the parameters submitted here.
            travel.enabled=true;
            travel.phase=item.extraData.x;
            travel.amplitude=item.extraData.y;
            travel.halfWindow=item.extraData.z;
            travel.closedLoop=!(item.featureFlags & pbr::kFeatureFlagPathTravelOpen);
            const auto& entry=m_matLib->get(item.material);
            if(entry.alphaMode!=pbr::AlphaMode::Opaque || entry.publishedScalars.mraoUnlit.w!=0.f ||
               entry.publishedScalars.transmissionVolume.w!=0.f)
                throw std::invalid_argument("unsupported captured path material");
        }
        EmissionOffsetSample offset{};
        if(item.translationCaptureIndex!=Item::kNoTranslationCapture) {
            if(item.translationCaptureIndex>=m_translationCaptureCount)
                throw std::invalid_argument("stale translated emission draw");
            const auto& recorded=m_translationCaptures[item.translationCaptureIndex];
            if(recorded.id!=item.emissionCaptureId ||
               std::bit_cast<std::uint64_t>(recorded.seconds)!=std::bit_cast<std::uint64_t>(item.emissionCaptureSeconds) ||
               item.groupModel!=recorded.resolved.groupModel ||
               item.bounds.center!=recorded.resolved.groupBounds.center ||
               item.bounds.radius!=recorded.resolved.groupBounds.radius || !recorded.resolved.offset.valid())
                throw std::invalid_argument("translated emission draw changed after resolution");
            offset=recorded.resolved.offset;
        }
        EmissionScaleSample scale{};
        if(item.scaleCaptureIndex!=Item::kNoTranslationCapture) {
            if(item.scaleCaptureIndex>=m_scaleCaptureCount)
                throw std::invalid_argument("stale radial emission draw");
            const auto& recorded=m_scaleCaptures[item.scaleCaptureIndex];
            if(recorded.id!=item.emissionCaptureId ||
               std::bit_cast<std::uint64_t>(recorded.seconds)!=std::bit_cast<std::uint64_t>(item.emissionCaptureSeconds) ||
               item.groupModel!=recorded.resolved.groupModel ||
               item.bounds.center!=recorded.resolved.groupBounds.center ||
               item.bounds.radius!=recorded.resolved.groupBounds.radius || !recorded.resolved.scale.valid())
                throw std::invalid_argument("radial emission draw changed after resolution");
            scale=recorded.resolved.scale;
        }
        if(!sample.add(item.emissionCaptureId,item.emissionCaptureSeconds,gain,travel,offset,scale))
            throw std::invalid_argument("duplicate, mixed-time or invalid emission draws");
        // This bounded evidence path submits the exact isolated draw; generic
        // indirect culling must not turn its receipt into an unexecuted intent.
        item.cullingEligible=false;item.multiDrawPacketEligible=false;
    }
    if(sample.valid() && m_digitalPanelFrameSample.valid() &&
       std::bit_cast<std::uint64_t>(sample.logicalSeconds)!=
       std::bit_cast<std::uint64_t>(m_digitalPanelFrameSample.logicalSeconds))
        throw std::invalid_argument("digital and emission draws use different caller times");
    m_emissionFrameSample=sample;
}

DrawQueue::MaterialDrawTraits DrawQueue::materialTraits(
        MaterialHandle material, bool requestedDoubleSided) const {
    MaterialDrawTraits traits{};
    traits.doubleSided = requestedDoubleSided;
    if (!m_matLib || material >= m_matLib->count()) return traits;

    // Freeze descriptor/UBO state once per call, then copy all classification
    // facts from that same publication for both typed and compatibility routes.
    const auto& entry = m_matLib->getForDraw(material);
    traits.doubleSided = requestedDoubleSided || entry.doubleSided;
    traits.alphaTestedShadow = entry.alphaTestedShadow;
    traits.usesSceneRefraction = entry.usesSceneRefraction;
    traits.usesSceneDepthWater = mayUseSceneDepthWater(entry);
    traits.executionClass = entry.executionClass;
    traits.hasTerrainLayerBindings = entry.hasTerrainLayerBindings;
    traits.terrainLayersComplete = entry.terrainLayersComplete;
    traits.domainArrayMaterial = entry.isDomainArray;
    return traits;
}

void DrawQueue::applyMaterialTraits(Item& item, const MaterialDrawTraits& traits) const noexcept {
    item.doubleSided = traits.doubleSided;
    item.alphaTestedShadow = traits.alphaTestedShadow;
    item.usesRefraction = traits.usesSceneRefraction;
    item.usesSceneDepthWater = traits.usesSceneDepthWater;
    item.executionClass = traits.executionClass;
    item.hasTerrainLayerBindings = traits.hasTerrainLayerBindings;
    item.terrainLayersComplete = traits.terrainLayersComplete;
    item.domainArrayMaterial = traits.domainArrayMaterial;
}

DrawQueue::Item DrawQueue::makeBaseItem(
        const vk::Mesh& mesh,
        MaterialHandle material,
        const math::mat4& groupModel,
        const math::vec4& baseColorTint,
        const DrawOptions& options,
        DrawVertexLayout layout) const {
    requireFiniteTint(baseColorTint);
    const EncodedDrawFeatures encoded =
        encodeDrawFeatures(options.features, layout, options.hasSkinning);
    if(!std::isfinite(options.emissionCaptureSeconds) ||
       std::abs(options.emissionCaptureSeconds)>1099511627776.0 ||
       (!options.emissionCaptureId && std::bit_cast<std::uint64_t>(options.emissionCaptureSeconds)!=0))
        throw std::invalid_argument("invalid emission capture annotation");

    // Path metadata replaces UV.x and vertex color in the full mesh shader.
    // Reject material pipelines that would interpret those lanes differently.
    if (options.features.pathTravel) {
        if (options.renderMode != pbr::RenderMode::Full || !m_matLib ||
            material >= m_matLib->count())
            throw std::invalid_argument("path travel requires an admitted full material");
        const auto& entry = m_matLib->get(material);
        if (entry.executionClass != MaterialExecutionClass::CorePbr ||
            entry.alphaMode != pbr::AlphaMode::Opaque || entry.alphaTestedShadow ||
            entry.publishedScalars.mraoUnlit.w != 0.0f ||
            entry.publishedScalars.transmissionVolume.w != 0.0f)
            throw std::invalid_argument("path travel requires opaque untextured lit core material");
    }

    Item item = makeEncodedBaseItem(mesh, material, groupModel, baseColorTint,
        options.renderMode, encoded.flags | encodeDrawVisibility(options.visibility), options.doubleSided,
        options.hasSkinning, encoded.extraData);
    item.emissionCaptureId = options.emissionCaptureId;
    item.emissionCaptureSeconds = options.emissionCaptureSeconds;
    return item;
}

DrawQueue::Item DrawQueue::makeEncodedBaseItem(
        const vk::Mesh& mesh,
        MaterialHandle material,
        const math::mat4& groupModel,
        const math::vec4& baseColorTint,
        pbr::RenderMode renderMode,
        std::uint32_t featureFlags,
        bool doubleSided,
        bool hasSkinning,
        const math::vec4& extraData) const {
    Item item{};
    item.mesh = &mesh;
    item.material = material;
    item.groupModel = groupModel;
    item.baseColorTint = baseColorTint;
    item.renderMode = renderMode;
    item.featureFlags = featureFlags;
    item.extraData = extraData;
    item.hasSkinning = hasSkinning;
    item.rigid32Vertex = (mesh.vertexFormat() == vk::MeshVertexFormat::Rigid32);
    // Raw callers may set the shader bit independently of the CPU skinning
    // boolean. Preserve their payload/publication, but never cull the resulting
    // palette-deformed geometry using an unposed rest bound.
    item.cullingEligible = (featureFlags &
        (pbr::kFeatureFlagSkinning | pbr::kFeatureFlagAlwaysRender)) == 0U;
    applyMaterialTraits(item, materialTraits(material, doubleSided));
    return item;
}

void DrawQueue::appendDirectChunks(
        const Item& base, WorldBoundsPreparation bounds, const char* caller) {
    static_assert(std::is_trivially_copyable_v<Item>,
                  "DrawQueue chunk publication requires value-only render items");
    const auto& chunks = base.mesh->chunks();
    if (chunks.empty()) return;
    // Admit the complete mesh before any chunk is visible. The reserved item
    // storage then permits publication without allocation or partial meshes.
    admitItems(chunks.size(), 1, caller);
    const bool windSway = (base.featureFlags & pbr::kFeatureFlagWindSway) != 0U;
    const auto windMode = foliageWindMode(base.featureFlags);
    math::AffineSphereTransform boundsTransform{};
    const VkBuffer identity = m_identityInstanceBuf->handle();
    for (const auto& chunk : chunks) {
        Item item = base;
        item.instanceBuf = identity;
        item.instanceOffset = 0;
        item.instanceCount = 1;
        item.bounds = windSway
            ? math::expandBoundingSphereForWorldSpaceWindSway(
                  chunk.bounds, base.groupModel, math::kMaxAdmittedWindSpeed, windMode)
            : chunk.bounds;
        // Preserve compatibility callers' immediate observation; production
        // classification still owns the final prepared world bounds for both.
        if (bounds == WorldBoundsPreparation::Immediate) {
            prepareItemWorldBounds(item, boundsTransform);
        }
        item.firstIndex = chunk.firstIndex;
        item.indexCount = chunk.indexCount;
        m_items.push_back(item);
    }
}

void DrawQueue::draw(
    const vk::Mesh& mesh,
    MaterialHandle material,
    const math::mat4& model,
    const math::vec4& baseColorTint,
    const DrawOptions& options) {
    if (mesh.chunks().empty()) return;
    Item item = makeBaseItem(
        mesh, material, model, baseColorTint, options, DrawVertexLayout::Full);
    item.temporalObject = options.temporalObject;
    item.temporalRigidCandidate = !options.hasSkinning &&
        std::holds_alternative<std::monostate>(options.features.deformation) &&
        options.temporalObject.valid();
    appendDirectChunks(item, WorldBoundsPreparation::Deferred, "DrawQueue::draw");
}

void DrawQueue::draw(const vk::Mesh& mesh,
                     MaterialHandle  material,
                     const math::mat4& model,
                     const math::vec4& baseColorTint,
                     pbr::RenderMode renderMode,
                     std::uint32_t   featureFlags,
                     bool            doubleSided,
                     bool            hasSkinning,
                     const math::vec4& extraData,
                     TemporalObjectId temporalObject) {
    Item item = makeEncodedBaseItem(mesh, material, model, baseColorTint,
        renderMode, featureFlags, doubleSided, hasSkinning, extraData);
    item.temporalObject = temporalObject;
    item.temporalRigidCandidate = !hasSkinning;
    appendDirectChunks(item, WorldBoundsPreparation::Immediate, "DrawQueue::draw");
}

void DrawQueue::appendCompactInstances(
        Item item, std::span<const vk::CompactInstanceData> instances,
        WorldBoundsPreparation bounds, const char* caller) {
    static_assert(std::is_trivially_copyable_v<Item>);
    if (instances.empty()) return;
    const VkDeviceSize bytes = checkedInstanceBytes(instances.size(), sizeof(vk::CompactInstanceData));
    admitItems(1, 1, caller);
    const bool windSway = (item.featureFlags & pbr::kFeatureFlagWindSway) != 0U;
    item.bounds = aggregateCompactInstanceBounds(
        item.mesh->bounds(), instances, windSway, foliageWindMode(item.featureFlags));
    // Wind is added by the shader after group placement, in world metres.
    // Classification must not shrink that allowance with a small group scale.
    item.boundsContainWorldWind = windSway;
    item.isCompact = true;
    item.firstIndex = 0;
    item.indexCount = item.mesh->indexCount();
    // Both the typed bit and its legacy compact alias select a deforming
    // transform. The static sphere cannot prove either geometry's visibility.
    constexpr auto kineticFlags = pbr::kFeatureFlagCompactKinetic | pbr::kFeatureFlagEpiSculptKinetic;
    item.cullingEligible = item.cullingEligible && (item.featureFlags & kineticFlags) == 0U;
    if (bounds == WorldBoundsPreparation::Immediate) {
        math::AffineSphereTransform boundsTransform{};
        prepareItemWorldBounds(item, boundsTransform);
    }

    // Every throwing count/capacity check precedes consuming the arena. Item
    // copies and publication into the reserved vector cannot throw afterwards.
    const ArenaSlice slice = allocateInstanceBytes(bytes, 16, caller);
    std::memcpy(slice.data, instances.data(), bytes);
    item.instanceBuf = m_instanceArenas[m_currentFrameForArena].buf->handle();
    item.instanceOffset = slice.offset;
    item.instanceCount = static_cast<std::uint32_t>(instances.size());
    m_items.push_back(item);
}

void DrawQueue::appendFullInstances(
        Item base, std::span<const vk::InstanceData> instances,
        const math::BoundingSphere* precomputedBounds,
        WorldBoundsPreparation bounds, const char* caller) {
    static_assert(std::is_trivially_copyable_v<Item>);
    if (instances.empty()) return;
    const auto& mesh = *base.mesh;
    const bool windSway = (base.featureFlags & pbr::kFeatureFlagWindSway) != 0U;
    const auto windMode = foliageWindMode(base.featureFlags);
    math::AffineSphereTransform boundsTransform{};
    base.boundsContainWorldWind = windSway;
    const VkDeviceSize bytes = checkedInstanceBytes(instances.size(), sizeof(vk::InstanceData));
    // A skinned group publishes C*K items but uploads K records only once.
    admitItems(mesh.chunks().size(), base.hasSkinning ? instances.size() : 1U, caller);
    const ArenaSlice slice = allocateInstanceBytes(bytes, 16, caller);
    std::memcpy(slice.data, instances.data(), bytes);
    const VkBuffer instanceBuffer = m_instanceArenas[m_currentFrameForArena].buf->handle();

    const bool useCloudEnvelope = !base.hasSkinning && !windSway && !precomputedBounds &&
                                 mesh.chunks().size() > 1U && instances.size() > 8U;
    const InstanceCloudEnvelope cloudEnvelope = useCloudEnvelope
        ? computeInstanceCloudEnvelope(mesh.bounds(), instances) : InstanceCloudEnvelope{};
    math::BoundingSphere cachedLocalBounds{};
    math::BoundingSphere cachedAggregate{};
    bool aggregateCached = false;
    for (const auto& chunk : mesh.chunks()) {
        if (base.hasSkinning) {
            for (std::size_t i = 0; i < instances.size(); ++i) {
                Item item = base;
                item.instanceBuf = instanceBuffer;
                item.instanceOffset = slice.offset + i * sizeof(vk::InstanceData);
                item.instanceCount = 1;
                item.bounds = math::transformBoundingSphereWithWindSway(
                    chunk.bounds, instances[i].model, windSway,
                    math::kMaxAdmittedWindSpeed, windMode);
                if (bounds == WorldBoundsPreparation::Immediate) {
                    prepareItemWorldBounds(item, boundsTransform);
                }
                item.firstIndex = chunk.firstIndex;
                item.indexCount = chunk.indexCount;
                item.jointOffset = std::bit_cast<std::uint32_t>(instances[i].pbrOverride.z);
                m_items.push_back(item);
            }
        } else {
            Item item = base;
            item.instanceBuf = instanceBuffer;
            item.instanceOffset = slice.offset;
            item.instanceCount = static_cast<std::uint32_t>(instances.size());
            if (precomputedBounds) {
                item.bounds = *precomputedBounds;
            } else if (useCloudEnvelope) {
                item.bounds = evaluateChunkBoundsFromEnvelope(cloudEnvelope, chunk.bounds);
            } else {
                // Adjacent chunks often share an authored sphere. Reuse its
                // O(K) aggregate while retaining distinct chunk index ranges.
                if (!aggregateCached || cachedLocalBounds.center != chunk.bounds.center ||
                    cachedLocalBounds.radius != chunk.bounds.radius) {
                    cachedLocalBounds = chunk.bounds;
                    cachedAggregate = aggregateInstanceBounds(
                        chunk.bounds, instances, windSway, windMode);
                    aggregateCached = true;
                }
                item.bounds = cachedAggregate;
            }
            if (bounds == WorldBoundsPreparation::Immediate) {
                prepareItemWorldBounds(item, boundsTransform);
            }
            item.firstIndex = chunk.firstIndex;
            item.indexCount = chunk.indexCount;
            m_items.push_back(item);
        }
    }
}

void DrawQueue::drawCompactInstanced(
    const vk::Mesh& mesh,
    MaterialHandle material,
    std::span<const vk::CompactInstanceData> instances,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options) {
    if (instances.empty()) return;
    const Item item = makeBaseItem(mesh, material, groupModel, baseColorTint,
                                   options, DrawVertexLayout::Compact);
    appendCompactInstances(item, instances, WorldBoundsPreparation::Deferred,
                           "DrawQueue::drawCompactInstanced");
}

void DrawQueue::drawCompactInstanced(
    const vk::Mesh& mesh,
    MaterialHandle material,
    std::span<const vk::CompactInstanceData> instances,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    pbr::RenderMode renderMode,
    std::uint32_t featureFlags,
    bool doubleSided,
    bool hasSkinning,
    const math::vec4& extraData) {
    if (instances.empty()) return;
    const Item item = makeEncodedBaseItem(mesh, material, groupModel, baseColorTint,
                                         renderMode, featureFlags, doubleSided, hasSkinning, extraData);
    appendCompactInstances(item, instances, WorldBoundsPreparation::Immediate,
                           "DrawQueue::drawCompactInstanced");
}

void DrawQueue::drawInstanced(
    const vk::Mesh& mesh,
    MaterialHandle material,
    std::span<const vk::InstanceData> instances,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options,
    const math::BoundingSphere* precomputedBounds) {
    if (instances.empty() || mesh.chunks().empty()) return;
    const Item base = makeBaseItem(mesh, material, groupModel, baseColorTint,
                                   options, DrawVertexLayout::Full);
    appendFullInstances(base, instances, precomputedBounds, WorldBoundsPreparation::Deferred,
                        "DrawQueue::drawInstanced");
}

void DrawQueue::drawInstanced(
    const vk::Mesh& mesh,
    MaterialHandle material,
    std::span<const vk::InstanceData> instances,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    pbr::RenderMode renderMode,
    std::uint32_t featureFlags,
    bool doubleSided,
    bool hasSkinning,
    const math::vec4& extraData) {
    if (instances.empty()) return;
    const Item base = makeEncodedBaseItem(mesh, material, groupModel, baseColorTint,
                                         renderMode, featureFlags, doubleSided, hasSkinning, extraData);
    // The compatibility API retains its upload even when the mesh has no chunks.
    appendFullInstances(base, instances, nullptr, WorldBoundsPreparation::Immediate,
                        "DrawQueue::drawInstanced");
}

void DrawQueue::drawOpaqueInstanceBatch(std::span<const OpaqueInstanceGroup> groups) {
    // Only the queue owner may call this operation. Preflight and publication
    // are synchronous: another submission cannot consume the checked space.
    constexpr const char* caller = "DrawQueue::drawOpaqueInstanceBatch";
    if (groups.empty()) return;
    requireDrawCapacity(DrawCapacityStage::SubmissionItems, m_items.size(),
                        m_drawItemCapacity, caller);
    if (groups.size() > m_drawItemCapacity)
        throw std::invalid_argument("DrawQueue: too many batch groups");
    auto& arena = m_instanceArenas[m_currentFrameForArena];
    auto* mapped = arena.buf ? static_cast<std::uint8_t*>(arena.buf->mapped()) : nullptr;
    if (!mapped || arena.buf->handle() == VK_NULL_HANDLE)
        throw std::invalid_argument("DrawQueue: unavailable batch arena");

    const auto finiteVec4 = [](const math::vec4& v) noexcept {
        return std::isfinite(v.x) && std::isfinite(v.y) &&
               std::isfinite(v.z) && std::isfinite(v.w);
    };
    const auto finiteSphere = [](const math::BoundingSphere& s) noexcept {
        return std::isfinite(s.center.x) && std::isfinite(s.center.y) &&
               std::isfinite(s.center.z) && std::isfinite(s.radius) && s.radius >= 0.0f;
    };
    const auto overlaps = [](const void* ptr, std::size_t bytes,
                             const void* other, std::size_t otherBytes) {
        if (!bytes || !otherBytes) return false;
        const auto a = reinterpret_cast<std::uintptr_t>(ptr);
        const auto b = reinterpret_cast<std::uintptr_t>(other);
        if (!ptr || !other || bytes > UINTPTR_MAX - a || otherBytes > UINTPTR_MAX - b)
            throw std::invalid_argument("DrawQueue: invalid batch address range");
        return a < b + otherBytes && b < a + bytes;
    };
    if (arena.capacity > std::numeric_limits<std::size_t>::max())
        throw std::overflow_error("DrawQueue: batch arena exceeds host range");
    if (m_items.capacity() > std::numeric_limits<std::size_t>::max() / sizeof(Item))
        throw std::overflow_error("DrawQueue: batch item storage exceeds host range");
    const auto arenaSize = static_cast<std::size_t>(arena.capacity);
    if (groups.size() > std::numeric_limits<std::size_t>::max() / sizeof(OpaqueInstanceGroup) ||
        overlaps(groups.data(), groups.size() * sizeof(OpaqueInstanceGroup), mapped, arenaSize) ||
        overlaps(groups.data(), groups.size() * sizeof(OpaqueInstanceGroup), m_items.data(),
                 m_items.capacity() * sizeof(Item)))
        throw std::invalid_argument("DrawQueue: batch groups alias frame storage");

    struct Copy { const void* source; VkDeviceSize offset; std::size_t bytes; };
    std::vector<Copy> copies;
    std::vector<Item> prepared;
    copies.reserve(groups.size());
    // Size scratch to actual chunk expansion, while enforcing the existing
    // frame budget before allocation and without mutating the frame.
    const std::size_t remainingItems = m_drawItemCapacity - m_items.size();
    std::size_t requiredItems = 0;
    for (const auto& group : groups) {
        if (group.instances.empty()) continue;
        if (!group.mesh) throw std::invalid_argument("DrawQueue: invalid batch mesh");
        const std::size_t chunkCount = group.mesh->chunks().size();
        requireDrawCapacity(DrawCapacityStage::SubmissionItems, chunkCount,
                            remainingItems - requiredItems, caller);
        requiredItems += chunkCount;
    }
    prepared.reserve(requiredItems);
    VkDeviceSize next = arena.byteOffset;
    const VkBuffer buffer = arena.buf->handle();
    for (const auto& group : groups) {
        if (group.instances.empty()) continue;
        if (!group.mesh || !group.mesh->hasBuffers() ||
            !group.mesh->hasCompleteTriangleChunkPartition() || group.mesh->chunks().empty())
            throw std::invalid_argument("DrawQueue: invalid batch mesh");
        if (!m_matLib || group.material >= m_matLib->count())
            throw std::invalid_argument("DrawQueue: invalid batch material");
        const auto& material = m_matLib->get(group.material);
        if (!material.refCount || material.alphaMode != pbr::AlphaMode::Opaque)
            throw std::invalid_argument("DrawQueue: batch requires a live opaque material");
        if (group.options.hasSkinning || group.options.features.windSway ||
            !std::holds_alternative<std::monostate>(group.options.features.deformation) ||
            group.options.renderMode != pbr::RenderMode::Full)
            throw std::invalid_argument("DrawQueue: unsupported batch render mode, deformation or skinning");
        if (!finiteSphere(group.bounds))
            throw std::invalid_argument("DrawQueue: invalid batch bounds");
        math::BoundingSphere worldBounds{};
        if (!math::AffineSphereTransform(group.groupModel).tryTransform(group.bounds, worldBounds))
            throw std::invalid_argument("DrawQueue: invalid batch placement");
        const auto bytes = checkedInstanceBytes(group.instances.size(), sizeof(vk::InstanceData));
        if (bytes > std::numeric_limits<std::size_t>::max())
            throw std::overflow_error("DrawQueue: batch data exceeds host range");
        const auto byteCount = static_cast<std::size_t>(bytes);
        if (overlaps(group.instances.data(), byteCount, mapped, arenaSize) ||
            overlaps(group.instances.data(), byteCount, m_items.data(), m_items.capacity() * sizeof(Item)))
            throw std::invalid_argument("DrawQueue: batch instances alias frame storage");
        if (next > VK_WHOLE_SIZE - 15u)
            throw std::overflow_error("DrawQueue: batch offset overflow");
        const VkDeviceSize aligned = (next + 15u) & ~VkDeviceSize{15u};
        requireDrawCapacity(DrawCapacityStage::InstanceBytes, bytes,
                            aligned <= arena.capacity ? arena.capacity - aligned : 0, caller);
        next = aligned + bytes;
        const auto chunks = group.mesh->chunks();
        requireDrawCapacity(DrawCapacityStage::SubmissionItems, chunks.size(),
                            m_drawItemCapacity - m_items.size() - prepared.size(), caller);
        const Item base = makeBaseItem(*group.mesh, group.material, group.groupModel,
                                       group.baseColorTint, group.options, DrawVertexLayout::Full);
        if (base.executionClass == MaterialExecutionClass::OpaqueUnlitGuide &&
            !analyticGuideDrawSupported(base))
            throw std::invalid_argument("DrawQueue: unsupported batch analytic guide draw");
        for (const auto& instance : group.instances) {
            if (!finiteVec4(instance.baseColorTint) || !finiteVec4(instance.pbrOverride) ||
                !finiteVec4(instance.velocity))
                throw std::invalid_argument("DrawQueue: non-finite batch instance");
            const math::AffineSphereTransform transform(instance.model);
            for (const auto& chunk : chunks) {
                math::BoundingSphere transformed{};
                if (!transform.tryTransform(chunk.bounds, transformed))
                    throw std::invalid_argument("DrawQueue: invalid instance transform or bounds");
                const double x = double(transformed.center.x) - group.bounds.center.x;
                const double y = double(transformed.center.y) - group.bounds.center.y;
                const double z = double(transformed.center.z) - group.bounds.center.z;
                if (std::sqrt(x*x + y*y + z*z) + double(transformed.radius) > double(group.bounds.radius))
                    throw std::invalid_argument("DrawQueue: batch bounds do not enclose instances");
            }
        }
        for (const auto& chunk : chunks) {
            Item item = base;
            item.instanceBuf = buffer;
            item.instanceOffset = aligned;
            item.instanceCount = static_cast<std::uint32_t>(group.instances.size());
            item.bounds = group.bounds;
            item.firstIndex = chunk.firstIndex;
            item.indexCount = chunk.indexCount;
            prepared.push_back(item);
        }
        copies.push_back({group.instances.data(), aligned, byteCount});
    }
    requireDrawCapacity(DrawCapacityStage::SubmissionItems, prepared.size(),
                        m_drawItemCapacity - m_items.size(), caller);
    if (m_items.capacity() < m_items.size() + prepared.size())
        throw std::logic_error("DrawQueue: frame item reservation was lost");

    // With retained vector capacity, standard allocator, and no-throw Item
    // copies, publication has no allocation or throwing operation. Arena bytes
    // are unpublished until the final offset update.
    static_assert(std::is_nothrow_copy_constructible_v<Item>);
    for (const Item& item : prepared) m_items.push_back(item);
    for (const Copy& copy : copies)
        std::memcpy(mapped + copy.offset, copy.source, copy.bytes);
    arena.byteOffset = next;
}

DrawQueue::ArenaSlice DrawQueue::reserveMappedInstances(
        std::size_t count, std::size_t stride, std::size_t itemsToPublish,
        const char* caller) {
    // Admit the complete publication before advancing the arena. The caller
    // then appends value-only Items into reserved storage without throwing.
    const VkDeviceSize bytes = checkedInstanceBytes(count, stride);
    admitItems(itemsToPublish, 1, caller);
    return allocateInstanceBytes(bytes, 16, caller);
}

void DrawQueue::setInstanceBounds(
        Item& item, const math::BoundingSphere* bounds) noexcept {
    item.bounds = bounds ? *bounds : math::BoundingSphere{
        math::vec3(0.0f), std::numeric_limits<float>::infinity()};
    item.boundsContainWorldWind = bounds &&
        (item.featureFlags & pbr::kFeatureFlagWindSway) != 0U;
    item.cullingEligible = item.cullingEligible && bounds != nullptr;
    item.worldBounds = {math::vec3(0.0f), 0.0f};
    item.worldBoundsValid = false;
}

std::span<vk::InstanceData> DrawQueue::publishMappedFullInstances(
        Item base, std::size_t count, const math::BoundingSphere* bounds,
        WorldBoundsPreparation preparation, const char* caller) {
    static_assert(std::is_trivially_copyable_v<Item>);
    static_assert(std::is_nothrow_copy_constructible_v<Item>);
    setInstanceBounds(base, bounds);
    const auto& chunks = base.mesh->chunks();
    // A zero-chunk mesh still returns a writable span. Items describe the
    // borrowed slice now; its records must be filled before collection ends.
    const ArenaSlice slice = reserveMappedInstances(
        count, sizeof(vk::InstanceData), chunks.size(), caller);
    base.instanceBuf = m_instanceArenas[m_currentFrameForArena].buf->handle();
    base.instanceOffset = slice.offset;
    base.instanceCount = static_cast<std::uint32_t>(count);
    base.translucent = false;
    base.jointOffset = 0;
    math::AffineSphereTransform boundsTransform{};
    for (const auto& chunk : chunks) {
        Item item = base;
        item.firstIndex = chunk.firstIndex;
        item.indexCount = chunk.indexCount;
        if (preparation == WorldBoundsPreparation::Immediate) {
            prepareItemWorldBounds(item, boundsTransform);
        }
        m_items.push_back(item);
    }
    return {static_cast<vk::InstanceData*>(slice.data), count};
}

std::span<vk::InstanceData> DrawQueue::drawInstancedDirect(
    const vk::Mesh& mesh, MaterialHandle material, std::size_t instanceCount,
    const math::mat4& groupModel, const math::vec4& baseColorTint,
    const DrawOptions& options, const math::BoundingSphere* precomputedBounds) {
    if (instanceCount == 0) return {};
    if (options.hasSkinning) {
        throw std::runtime_error(
            "DrawQueue::drawInstancedDirect: skinning requires caller-authored instance data");
    }
    const Item base = makeBaseItem(
        mesh, material, groupModel, baseColorTint, options, DrawVertexLayout::Full);
    if ((base.featureFlags & pbr::kFeatureFlagSkinning) != 0U) {
        throw std::runtime_error("DrawQueue::drawInstancedDirect: skinning is unsupported");
    }
    return publishMappedFullInstances(base, instanceCount, precomputedBounds,
        WorldBoundsPreparation::Deferred, "DrawQueue::drawInstancedDirect");
}

std::span<vk::InstanceData> DrawQueue::drawInstancedDirect(
    const vk::Mesh& mesh, MaterialHandle material, std::size_t instanceCount,
    const math::mat4& groupModel, const math::vec4& baseColorTint,
    pbr::RenderMode renderMode, std::uint32_t featureFlags, bool doubleSided,
    bool hasSkinning, const math::vec4& extraData,
    std::optional<math::BoundingSphere> groupBounds) {
    if (instanceCount == 0) return {};
    if (hasSkinning || (featureFlags & pbr::kFeatureFlagSkinning) != 0U) {
        throw std::runtime_error("DrawQueue::drawInstancedDirect: skinning is unsupported");
    }
    const Item base = makeEncodedBaseItem(mesh, material, groupModel, baseColorTint,
        renderMode, featureFlags, doubleSided, hasSkinning, extraData);
    return publishMappedFullInstances(base, instanceCount,
        groupBounds ? &*groupBounds : nullptr, WorldBoundsPreparation::Immediate,
        "DrawQueue::drawInstancedDirect");
}

std::span<vk::CompactInstanceData> DrawQueue::drawCompactInstancedDirect(
    const vk::Mesh& mesh, MaterialHandle material, std::size_t instanceCount,
    const math::mat4& groupModel, const math::vec4& baseColorTint,
    const DrawOptions& options, const math::BoundingSphere* precomputedBounds) {
    if (instanceCount == 0) return {};
    static_assert(std::is_trivially_copyable_v<Item>);
    static_assert(std::is_nothrow_copy_constructible_v<Item>);
    Item item = makeBaseItem(
        mesh, material, groupModel, baseColorTint, options, DrawVertexLayout::Compact);
    setInstanceBounds(item, precomputedBounds);
    constexpr auto kineticFlags = pbr::kFeatureFlagCompactKinetic |
        pbr::kFeatureFlagEpiSculptKinetic;
    item.cullingEligible = item.cullingEligible && (item.featureFlags & kineticFlags) == 0U;
    item.isCompact = true;
    item.firstIndex = 0;
    item.indexCount = mesh.indexCount();
    const ArenaSlice slice = reserveMappedInstances(instanceCount,
        sizeof(vk::CompactInstanceData), 1, "DrawQueue::drawCompactInstancedDirect");
    item.instanceBuf = m_instanceArenas[m_currentFrameForArena].buf->handle();
    item.instanceOffset = slice.offset;
    item.instanceCount = static_cast<std::uint32_t>(instanceCount);
    item.translucent = false;
    m_items.push_back(item);
    return {static_cast<vk::CompactInstanceData*>(slice.data), instanceCount};
}

void DrawQueue::drawTranslucent(
    const vk::Mesh& mesh,
    MaterialHandle material,
    const math::mat4& model,
    const math::vec4& baseColorTint,
    const DrawOptions& options) {
    if (options.features.pathTravel)
        throw std::invalid_argument("path travel is unavailable for translucent draws");
    if (!m_meshPass || !m_meshPass->translucentPipelinesAvailable()) return;
    const std::size_t firstItem = m_items.size();
    draw(mesh, material, model, baseColorTint, options);
    for (std::size_t index = firstItem; index < m_items.size(); ++index) {
        m_items[index].translucent = true;
    }
}

void DrawQueue::drawTranslucent(const vk::Mesh& mesh,
                                MaterialHandle  material,
                                const math::mat4& model,
                                const math::vec4& baseColorTint,
                                pbr::RenderMode renderMode,
                                std::uint32_t   featureFlags,
                                bool            doubleSided,
                                bool            hasSkinning,
                                const math::vec4& extraData,
                                TemporalObjectId temporalObject) {
    if (!m_meshPass || !m_meshPass->translucentPipelinesAvailable()) return;
    const std::size_t firstItem = m_items.size();
    draw(mesh, material, model, baseColorTint, renderMode, featureFlags, doubleSided, hasSkinning, extraData, temporalObject);
    for (std::size_t index = firstItem; index < m_items.size(); ++index) {
        m_items[index].translucent = true;
    }
}

void DrawQueue::drawTranslucentInstanced(
    const vk::Mesh& mesh,
    MaterialHandle material,
    std::span<const vk::InstanceData> instances,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options,
    const math::BoundingSphere* precomputedBounds) {
    if (options.features.pathTravel)
        throw std::invalid_argument("path travel is unavailable for translucent draws");
    if (!m_meshPass || !m_meshPass->translucentPipelinesAvailable()) return;
    const std::size_t firstItem = m_items.size();
    drawInstanced(mesh, material, instances, groupModel, baseColorTint, options, precomputedBounds);
    for (std::size_t index = firstItem; index < m_items.size(); ++index) {
        m_items[index].translucent = true;
    }
}

void DrawQueue::drawTranslucentInstanced(const vk::Mesh& mesh,
                                         MaterialHandle  material,
                                         std::span<const vk::InstanceData> instances,
                                         const math::mat4& groupModel,
                                         const math::vec4& baseColorTint,
                                         pbr::RenderMode renderMode,
                                         std::uint32_t   featureFlags,
                                         bool            doubleSided,
                                         bool            hasSkinning,
                                         const math::vec4& extraData) {
    if (!m_meshPass || !m_meshPass->translucentPipelinesAvailable()) return;
    const std::size_t firstItem = m_items.size();
    drawInstanced(mesh, material, instances, groupModel, baseColorTint, renderMode, featureFlags, doubleSided, hasSkinning, extraData);
    for (std::size_t index = firstItem; index < m_items.size(); ++index) {
        m_items[index].translucent = true;
    }
}

std::span<vk::InstanceData> DrawQueue::drawTranslucentInstancedDirect(
    const vk::Mesh& mesh,
    MaterialHandle material,
    std::size_t instanceCount,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options,
    const math::BoundingSphere* precomputedBounds) {
    if (options.features.pathTravel)
        throw std::invalid_argument("path travel is unavailable for translucent draws");
    if (!m_meshPass || !m_meshPass->translucentPipelinesAvailable()) return {};
    const std::size_t firstItem = m_items.size();
    auto span = drawInstancedDirect(
        mesh, material, instanceCount, groupModel, baseColorTint, options, precomputedBounds);
    for (std::size_t index = firstItem; index < m_items.size(); ++index) {
        m_items[index].translucent = true;
    }
    return span;
}

void DrawQueue::publishExternalInstances(
        Item base, VkBuffer instanceBuf, VkDeviceSize instanceOffset,
        std::uint32_t instanceCount, ExternalInstanceTopology topology,
        WorldBoundsPreparation bounds, const char* caller) {
    static_assert(std::is_trivially_copyable_v<Item>);
    static_assert(std::is_nothrow_copy_constructible_v<Item>);
    const auto& chunks = base.mesh->chunks();
    admitItems(topology == ExternalInstanceTopology::WholeMesh ? 1 : chunks.size(),
               1, caller);
    setInstanceBounds(base, nullptr);
    base.instanceBuf = instanceBuf;
    base.instanceOffset = instanceOffset;
    base.instanceCount = instanceCount;
    base.firstInstance = 0;
    base.externalInstanceStream = true;
    math::AffineSphereTransform boundsTransform{};
    if (topology == ExternalInstanceTopology::WholeMesh) {
        base.firstIndex = 0;
        base.indexCount = base.mesh->indexCount();
        if (bounds == WorldBoundsPreparation::Immediate) {
            prepareItemWorldBounds(base, boundsTransform);
        }
        m_items.push_back(base);
        return;
    }
    for (const auto& chunk : chunks) {
        Item item = base;
        item.firstIndex = chunk.firstIndex;
        item.indexCount = chunk.indexCount;
        if (bounds == WorldBoundsPreparation::Immediate) {
            prepareItemWorldBounds(item, boundsTransform);
        }
        m_items.push_back(item);
    }
}

void DrawQueue::drawExternalInstanced(
    const vk::Mesh& mesh,
    MaterialHandle material,
    VkBuffer instanceBuf,
    VkDeviceSize instanceOffset,
    std::uint32_t instanceCount,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options) {
    if (instanceCount == 0 || instanceBuf == VK_NULL_HANDLE) return;
    Item item = makeBaseItem(mesh, material, groupModel, baseColorTint, options,
                             DrawVertexLayout::Full);
    publishExternalInstances(item, instanceBuf, instanceOffset, instanceCount,
        ExternalInstanceTopology::WholeMesh, WorldBoundsPreparation::Deferred,
        "DrawQueue::drawExternalInstanced");
}

void DrawQueue::drawExternalInstanced(
    const vk::Mesh& mesh, MaterialHandle material,
    VkBuffer instanceBuf, VkDeviceSize instanceOffset, std::uint32_t instanceCount,
    const math::mat4& groupModel, const math::vec4& baseColorTint,
    pbr::RenderMode renderMode, std::uint32_t featureFlags,
    bool doubleSided, bool hasSkinning, const math::vec4& extraData,std::uint8_t viewMask) {
    if (instanceCount == 0 || instanceBuf == VK_NULL_HANDLE) return;
    Item item = makeEncodedBaseItem(mesh, material, groupModel, baseColorTint,
        renderMode, featureFlags, doubleSided, hasSkinning, extraData);
    item.viewMask = viewMask;
    publishExternalInstances(item, instanceBuf, instanceOffset, instanceCount,
        ExternalInstanceTopology::Chunks, WorldBoundsPreparation::Immediate,
        "DrawQueue::drawExternalInstanced");
}

void DrawQueue::drawExternalInstancedBounded(
    const vk::Mesh& mesh,
    MaterialHandle material,
    VkBuffer instanceBuf,
    VkDeviceSize instanceOffset,
    std::uint32_t instanceCount,
    const math::BoundingSphere& bounds,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options,
    std::uint32_t firstInstance,
    std::span<const math::BoundingSphere> chunkBounds,
    bool affine64Instances) {
    if (instanceCount == 0) return;
    if (instanceCount - 1 > std::numeric_limits<std::uint32_t>::max() - firstInstance) {
        throw std::overflow_error("DrawQueue: external instance range exceeds the draw ABI");
    }

    const auto& chunks = mesh.chunks();
    if (!chunkBounds.empty()) {
        if (chunkBounds.size() != chunks.size()) {
            throw std::invalid_argument("DrawQueue: external chunk bounds must cover every mesh chunk");
        }
        if (!mesh.hasCompleteTriangleChunkPartition()) {
            throw std::invalid_argument(
                "DrawQueue: external chunk replay requires a complete triangle partition");
        }
        for (const auto& bound : chunkBounds) {
            if (!std::isfinite(bound.center.x) || !std::isfinite(bound.center.y) ||
                !std::isfinite(bound.center.z) || !std::isfinite(bound.radius) ||
                bound.radius < 0.0f) {
                throw std::invalid_argument("DrawQueue: external chunk bounds must be finite and nonnegative");
            }
        }
    }
    admitItems(chunkBounds.empty() ? 1 : chunks.size(), 1,
               "DrawQueue::drawExternalInstancedBounded");
    Item item = makeBaseItem(
        mesh, material, groupModel, baseColorTint, options,
        DrawVertexLayout::Full);
    item.instanceBuf = instanceBuf;
    item.instanceOffset = instanceOffset;
    item.instanceCount = instanceCount;
    item.firstInstance = firstInstance;
    item.firstIndex = 0;
    item.indexCount = mesh.indexCount();
    item.bounds = bounds;
    item.cullingEligible = options.visibility != VisibilityPolicy::AlwaysRender;
    item.boundsContainWorldWind = options.features.windSway;
    item.affine64Instance = affine64Instances;
    item.multiDrawPacketEligible = true;
    if (chunkBounds.empty()) {
        m_items.push_back(item);
    } else {
        // Only ranges/bounds change. All chunks read the same resident instance
        // slice, including firstInstance and material/feature semantics.
        for (std::size_t i = 0; i < chunks.size(); ++i) {
            item.firstIndex = chunks[i].firstIndex;
            item.indexCount = chunks[i].indexCount;
            item.bounds = chunkBounds[i];
            m_items.push_back(item);
        }
    }
}

void DrawQueue::drawExternalInstancedTranslated(
    const vk::Mesh& mesh,MaterialHandle material,
    VkBuffer instanceBuf,VkDeviceSize instanceOffset,
    const math::BoundingSphere& restBounds,math::vec2 offset,float maxOffsetMetres,
    const math::mat4& worldFromContent,const math::vec4& baseColorTint,
    const DrawOptions& options,std::uint32_t firstInstance) {
    if(!options.emissionCaptureId || instanceBuf==VK_NULL_HANDLE || !mesh.indexCount() ||
       options.renderMode!=pbr::RenderMode::Full || options.hasSkinning ||
       options.features.shadows || options.features.windSway ||
       options.features.pathTravel || options.features.arcLengthPulse ||
       !std::holds_alternative<std::monostate>(options.features.deformation))
        throw std::invalid_argument("unsupported translated emission draw intent");
    if(m_translationCaptureCount>=m_translationCaptures.size())
        throw std::overflow_error("translated emission draw limit");
    if(!m_matLib || material>=m_matLib->count())
        throw std::invalid_argument("missing translated emission material");
    const auto& entry=m_matLib->get(material);
    if(entry.executionClass!=MaterialExecutionClass::CorePbr ||
       entry.alphaMode!=pbr::AlphaMode::Opaque || entry.alphaTestedShadow || entry.publishedScalars.mraoUnlit.w!=0.f)
        throw std::invalid_argument("translated emission requires opaque lit core material");
    const auto resolved=resolveContentTranslation(worldFromContent,restBounds,offset,maxOffsetMetres);
    if(!resolved)throw std::invalid_argument("invalid content translation or sweep bound");
    // The existing bounded entry publishes one complete aggregate draw. All
    // translation validation/capacity checks happen first; record publication
    // after enqueue is fixed-size assignment and cannot allocate or throw.
    drawExternalInstancedBounded(mesh,material,instanceBuf,instanceOffset,1,
        resolved->groupBounds,resolved->groupModel,baseColorTint,options,firstInstance,{});
    auto& item=m_items.back();
    item.translationCaptureIndex=static_cast<std::uint32_t>(m_translationCaptureCount);
    item.cullingEligible=false;item.multiDrawPacketEligible=false;
    m_translationCaptures[m_translationCaptureCount++]={options.emissionCaptureId,options.emissionCaptureSeconds,*resolved};
}

void DrawQueue::drawExternalInstancedRadial(
    const vk::Mesh& mesh,MaterialHandle material,
    VkBuffer instanceBuf,VkDeviceSize instanceOffset,
    const math::BoundingSphere& restBounds,math::vec2 center,
    float factor,float minScale,float maxScale,const math::mat4& worldFromContent,
    const math::vec4& baseColorTint,const DrawOptions& options,std::uint32_t firstInstance) {
    if(!options.emissionCaptureId || instanceBuf==VK_NULL_HANDLE || !mesh.indexCount() ||
       options.renderMode!=pbr::RenderMode::Full || options.hasSkinning ||
       options.features.shadows || options.features.windSway ||
       options.features.pathTravel || options.features.arcLengthPulse ||
       !std::holds_alternative<std::monostate>(options.features.deformation))
        throw std::invalid_argument("unsupported radial emission draw intent");
    if(m_scaleCaptureCount>=m_scaleCaptures.size())throw std::overflow_error("radial emission draw limit");
    if(!m_matLib || material>=m_matLib->count())throw std::invalid_argument("missing radial emission material");
    const auto& entry=m_matLib->get(material);
    if(entry.executionClass!=MaterialExecutionClass::CorePbr ||
       entry.alphaMode!=pbr::AlphaMode::Opaque || entry.alphaTestedShadow || entry.publishedScalars.mraoUnlit.w!=0.f)
        throw std::invalid_argument("radial emission requires opaque lit core material");
    const auto resolved=resolveContentRadialScale(worldFromContent,restBounds,center,factor,minScale,maxScale);
    if(!resolved)throw std::invalid_argument("invalid content radial scale or sweep bound");
    drawExternalInstancedBounded(mesh,material,instanceBuf,instanceOffset,1,
        resolved->groupBounds,resolved->groupModel,baseColorTint,options,firstInstance,{});
    auto& item=m_items.back();
    item.scaleCaptureIndex=static_cast<std::uint32_t>(m_scaleCaptureCount);
    item.cullingEligible=false;item.multiDrawPacketEligible=false;
    m_scaleCaptures[m_scaleCaptureCount++]={options.emissionCaptureId,options.emissionCaptureSeconds,*resolved};
}

void DrawQueue::drawExternalCompactInstanced(
    const vk::Mesh& mesh,
    MaterialHandle material,
    VkBuffer instanceBuf,
    VkDeviceSize instanceOffset,
    std::uint32_t instanceCount,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options) {
    if (instanceCount == 0 || instanceBuf == VK_NULL_HANDLE) return;
    Item item = makeBaseItem(mesh, material, groupModel, baseColorTint, options,
                             DrawVertexLayout::Compact);
    item.isCompact = true;
    publishExternalInstances(item, instanceBuf, instanceOffset, instanceCount,
        ExternalInstanceTopology::WholeMesh, WorldBoundsPreparation::Deferred,
        "DrawQueue::drawExternalCompactInstanced");
}

void DrawQueue::drawExternalCompactInstanced(
    const vk::Mesh& mesh, MaterialHandle material,
    VkBuffer instanceBuf, VkDeviceSize instanceOffset, std::uint32_t instanceCount,
    const math::mat4& groupModel, const math::vec4& baseColorTint,
    pbr::RenderMode renderMode, std::uint32_t featureFlags,
    bool doubleSided, bool hasSkinning, const math::vec4& extraData,std::uint8_t viewMask) {
    if (instanceCount == 0 || instanceBuf == VK_NULL_HANDLE) return;
    Item item = makeEncodedBaseItem(mesh, material, groupModel, baseColorTint,
        renderMode, featureFlags, doubleSided, hasSkinning, extraData);
    item.isCompact = true;
    item.viewMask = viewMask;
    publishExternalInstances(item, instanceBuf, instanceOffset, instanceCount,
        ExternalInstanceTopology::Chunks, WorldBoundsPreparation::Immediate,
        "DrawQueue::drawExternalCompactInstanced");
}

void DrawQueue::drawExternalVertexStream(
    const vk::Mesh& topologyMesh, MaterialHandle material,
    VkBuffer vertexBuf, VkDeviceSize vertexOffset,
    const math::mat4& groupModel, const math::vec4& baseColorTint,
    pbr::RenderMode renderMode, std::uint32_t featureFlags,
    bool doubleSided, const math::vec4& extraData, bool translucent) {
    if (vertexBuf == VK_NULL_HANDLE || !topologyMesh.hasBuffers()) return;
    const auto matTraits = materialTraits(material, false);
    const bool waterVertex = topologyMesh.vertexFormat() == vk::MeshVertexFormat::Water;
    // A water stream can only enter the explicitly owned 48-byte translucent
    // family. Refuse before enqueue rather than binding the canonical ABI.
    if (waterVertex && (!translucent || !m_meshPass ||
        renderMode == pbr::RenderMode::ImplicitGBufferInjection ||
        (featureFlags & pbr::kFeatureFlagSkinning) != 0u ||
        !m_meshPass->waterVertexPipelineAvailable(
            matTraits.alphaTestedShadow, doubleSided || matTraits.doubleSided))) return;

    for (const auto& chunk : topologyMesh.chunks()) {
        Item item{};
        item.mesh = &topologyMesh;
        item.material = material;
        item.groupModel = groupModel;
        item.baseColorTint = baseColorTint;
        item.renderMode = renderMode;
        item.featureFlags = featureFlags;
        item.extraData = extraData;
        item.instanceBuf = m_identityInstanceBuf->handle();
        item.instanceOffset = 0U;
        item.instanceCount = 1U;
        item.translucent = translucent;
        item.usesRefraction = matTraits.usesSceneRefraction;
        item.usesSceneDepthWater = matTraits.usesSceneDepthWater;
        item.doubleSided = doubleSided || matTraits.doubleSided;
        item.alphaTestedShadow = matTraits.alphaTestedShadow;
        item.executionClass = matTraits.executionClass;
        item.hasTerrainLayerBindings = matTraits.hasTerrainLayerBindings;
        item.terrainLayersComplete = matTraits.terrainLayersComplete;
        item.bounds = chunk.bounds;
        item.worldBounds = math::transformBoundingSphere(item.bounds, item.groupModel);
        item.firstIndex = chunk.firstIndex;
        item.indexCount = chunk.indexCount;
        item.dynamicVbo = vertexBuf;
        item.dynamicVboOffset = vertexOffset;
        item.cullingEligible = false;
        item.externalVertexStream = true;
        item.waterVertex = waterVertex;
        m_items.push_back(item);
    }
}

void DrawQueue::drawExternalVertexIndirect(
    MaterialHandle material,
    VkBuffer vertexBuf, VkDeviceSize vertexOffset,
    VkBuffer indirectBuf, VkDeviceSize indirectOffset,
    const math::BoundingSphere& bounds,
    const math::mat4& groupModel, const math::vec4& baseColorTint,
    pbr::RenderMode renderMode, std::uint32_t featureFlags,
    bool doubleSided, const math::vec4& extraData) {
    if (vertexBuf == VK_NULL_HANDLE || indirectBuf == VK_NULL_HANDLE) return;
    const auto matTraits = materialTraits(material, false);

    Item item{};
    item.mesh = nullptr;
    item.material = material;
    item.groupModel = groupModel;
    item.baseColorTint = baseColorTint;
    item.renderMode = renderMode;
    item.featureFlags = featureFlags;
    item.extraData = extraData;
    item.instanceBuf = m_identityInstanceBuf->handle();
    item.instanceOffset = 0U;
    item.instanceCount = 1U;
    item.translucent = false;
    item.usesRefraction = matTraits.usesSceneRefraction;
    item.usesSceneDepthWater = matTraits.usesSceneDepthWater;
    item.doubleSided = doubleSided || matTraits.doubleSided;
    item.alphaTestedShadow = matTraits.alphaTestedShadow;
    item.executionClass = matTraits.executionClass;
    item.hasTerrainLayerBindings = matTraits.hasTerrainLayerBindings;
    item.terrainLayersComplete = matTraits.terrainLayersComplete;
    item.bounds = bounds;
    item.worldBounds = math::transformBoundingSphere(item.bounds, item.groupModel);
    item.dynamicVbo = vertexBuf;
    item.dynamicVboOffset = vertexOffset;
    item.indirectBuf = indirectBuf;
    item.indirectOffset = indirectOffset;
    item.indirectDrawCount = 1U;
    item.indirectStride = sizeof(VkDrawIndirectCommand);
    item.isIndirect = true;
    item.nonIndexedIndirect = true;
    item.cullingEligible = false;
    item.externalVertexStream = true;
    m_items.push_back(item);
}

bool DrawQueue::drawExternalTranslucentVertexStream(
    const vk::Mesh& topologyMesh, MaterialHandle material,
    VkBuffer vertexBuf, VkDeviceSize vertexOffset,
    const math::mat4& groupModel, const math::vec4& baseColorTint,
    pbr::RenderMode renderMode, std::uint32_t featureFlags,
    bool doubleSided, const math::vec4& extraData) {
    if (!m_meshPass || !m_meshPass->translucentPipelinesAvailable()) return false;
    const std::size_t firstItem = m_items.size();
    drawExternalVertexStream(topologyMesh, material, vertexBuf, vertexOffset,
        groupModel, baseColorTint, renderMode, featureFlags, doubleSided, extraData, true);
    return m_items.size() != firstItem;
}

bool DrawQueue::drawExternalTranslucentVertexIndirect(
    MaterialHandle material, VkBuffer vertexBuf, VkDeviceSize vertexOffset,
    VkBuffer indirectBuf, VkDeviceSize indirectOffset,
    const math::BoundingSphere& bounds, const math::mat4& groupModel,
    const math::vec4& baseColorTint, pbr::RenderMode renderMode,
    std::uint32_t featureFlags, bool doubleSided, const math::vec4& extraData) {
    if (!m_meshPass || !m_meshPass->translucentPipelinesAvailable()) return false;
    const std::size_t firstItem = m_items.size();
    drawExternalVertexIndirect(material, vertexBuf, vertexOffset, indirectBuf,
        indirectOffset, bounds, groupModel, baseColorTint, renderMode,
        featureFlags, doubleSided, extraData);
    for (std::size_t i = firstItem; i < m_items.size(); ++i) m_items[i].translucent = true;
    return m_items.size() != firstItem;
}

bool DrawQueue::canDrawIndexedIndirect(VkDeviceSize offset,
    std::uint32_t drawCount, std::uint32_t stride) const noexcept {
    const auto capacity = m_meshPass ? m_meshPass->indirectDrawCountLimit() : 0U;
    if (drawCount == 0U || drawCount > capacity) return false;
    // Capacity already includes the actual device's commands-per-call limit.
    // Reuse the recorder's interval validation, including last-command padding
    // and overflow, without walking commands or reading GPU-authored contents.
    return IndirectDrawBatches::make(offset, drawCount, stride,
        sizeof(VkDrawIndexedIndirectCommand), capacity).has_value();
}

bool DrawQueue::canSubmitIndexedIndirect(const vk::Mesh& mesh,
    VkBuffer indirectBuf, VkDeviceSize indirectOffset, std::uint32_t drawCount,
    std::uint32_t stride, VkBuffer instanceBuf) const noexcept {
    return drawCount != 0 && indirectBuf != VK_NULL_HANDLE &&
        instanceBuf != VK_NULL_HANDLE &&
        mesh.vertexFormat() == vk::MeshVertexFormat::Canonical &&
        mesh.hasBuffers() && !mesh.chunks().empty() &&
        canDrawIndexedIndirect(indirectOffset, drawCount, stride);
}

void DrawQueue::publishIndexedIndirect(Item base, VkBuffer indirectBuf,
    VkDeviceSize indirectOffset, std::uint32_t drawCount, std::uint32_t stride,
    VkBuffer instanceBuf, VkDeviceSize instanceOffset) {
    static_assert(std::is_trivially_copyable_v<Item>);
    static_assert(std::is_nothrow_copy_constructible_v<Item>);
    admitItems(1, 1, "DrawQueue::drawExternalIndexedIndirect");
    setInstanceBounds(base, nullptr);
    base.instanceBuf = instanceBuf;
    base.instanceOffset = instanceOffset;
    base.instanceCount = 0; // GPU determined
    base.firstInstance = 0;
    base.firstIndex = 0;
    base.indexCount = 0;
    base.translucent = false;
    base.indirectBuf = indirectBuf;
    base.indirectOffset = indirectOffset;
    base.indirectDrawCount = drawCount;
    base.indirectStride = stride;
    base.isIndirect = true;
    base.nonIndexedIndirect = false;
    base.externalInstanceStream = true;
    m_items.push_back(base);
}

void DrawQueue::drawExternalIndexedIndirect(
    const vk::Mesh& mesh, MaterialHandle material,
    VkBuffer indirectBuf, VkDeviceSize indirectOffset, std::uint32_t drawCount, std::uint32_t stride,
    VkBuffer instanceBuf, VkDeviceSize instanceOffset,
    const math::mat4& groupModel, const math::vec4& baseColorTint,
    pbr::RenderMode renderMode, std::uint32_t featureFlags,
    bool doubleSided, bool hasSkinning, const math::vec4& extraData, bool isCompact) {
    if (!canSubmitIndexedIndirect(mesh, indirectBuf, indirectOffset, drawCount,
                                  stride, instanceBuf)) return;
    Item item = makeEncodedBaseItem(mesh, material, groupModel, baseColorTint,
        renderMode, featureFlags, doubleSided, hasSkinning, extraData);
    item.isCompact = isCompact;
    publishIndexedIndirect(item, indirectBuf, indirectOffset, drawCount, stride,
                           instanceBuf, instanceOffset);
}

void DrawQueue::drawExternalIndexedIndirect(
    const vk::Mesh& mesh,
    MaterialHandle material,
    VkBuffer indirectBuf,
    VkDeviceSize indirectOffset,
    std::uint32_t drawCount,
    std::uint32_t stride,
    VkBuffer instanceBuf,
    VkDeviceSize instanceOffset,
    const math::mat4& groupModel,
    const math::vec4& baseColorTint,
    const DrawOptions& options) {
    if (!canSubmitIndexedIndirect(mesh, indirectBuf, indirectOffset, drawCount,
                                  stride, instanceBuf)) return;

    Item item = makeBaseItem(
        mesh, material, groupModel, baseColorTint, options,
        DrawVertexLayout::Full);
    item.isCompact = false;
    publishIndexedIndirect(item, indirectBuf, indirectOffset, drawCount, stride,
                           instanceBuf, instanceOffset);
}

} // namespace mgfx
