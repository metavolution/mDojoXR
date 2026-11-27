// Exercise real DrawQueue submission with resident Vulkan resources, without
// a window, shaders, frame rendering or headset. Never compare struct padding.
#include "mgfx/MaterialLibrary.h"
#include "mgfx/scene/SceneDraw.h"
#include "mgfx/scene/SceneReplayItemCount.h"
#include "mgfx/scene/StaticSceneDrawCache.h"
#include "render/DojoEnvironment.h"
#include "render/DojoSceneLayout.h"
#include "render/Room01sLeanFloor.h"

#include <array>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <type_traits>

static_assert(!std::is_constructible_v<mgfx::scene::StaticSceneDrawCache,
                                     mgfx::scene::SceneHandle&&, bool>);

namespace {
thread_local bool rejectAllocations = false;
struct NoAllocation {
    NoAllocation() { rejectAllocations = true; }
    ~NoAllocation() { rejectAllocations = false; }
};
unsigned checks = 0;
void expect(bool value, const char* message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}
bool sameMatrix(const mgfx::math::mat4& a, const mgfx::math::mat4& b) {
    for (int c = 0; c < 4; ++c)
        if (!glm::all(glm::equal(a[c], b[c]))) return false;
    return true;
}
bool sameItem(const mgfx::DrawQueue::Item& a, const mgfx::DrawQueue::Item& b) {
    return sameMatrix(a.groupModel, b.groupModel) &&
        glm::all(glm::equal(a.baseColorTint, b.baseColorTint)) &&
        glm::all(glm::equal(a.extraData, b.extraData)) &&
        glm::all(glm::equal(a.bounds.center, b.bounds.center)) &&
        glm::all(glm::equal(a.worldBounds.center, b.worldBounds.center)) &&
        std::tie(a.mesh, a.material, a.renderMode, a.featureFlags, a.instanceBuf,
            a.instanceOffset, a.instanceCount, a.firstInstance, a.translucent,
            a.doubleSided, a.alphaTestedShadow, a.executionClass, a.isCompact,
            a.bounds.radius, a.boundsContainWorldWind, a.worldBounds.radius,
            a.worldBoundsValid, a.firstIndex, a.indexCount, a.hasSkinning,
            a.jointOffset, a.dynamicVbo, a.dynamicVboOffset, a.indirectBuf,
            a.indirectOffset, a.indirectDrawCount, a.indirectStride, a.isIndirect,
            a.multiDrawPacketEligible, a.cullingEligible, a.cullingIndex) ==
        std::tie(b.mesh, b.material, b.renderMode, b.featureFlags, b.instanceBuf,
            b.instanceOffset, b.instanceCount, b.firstInstance, b.translucent,
            b.doubleSided, b.alphaTestedShadow, b.executionClass, b.isCompact,
            b.bounds.radius, b.boundsContainWorldWind, b.worldBounds.radius,
            b.worldBoundsValid, b.firstIndex, b.indexCount, b.hasSkinning,
            b.jointOffset, b.dynamicVbo, b.dynamicVboOffset, b.indirectBuf,
            b.indirectOffset, b.indirectDrawCount, b.indirectStride, b.isIndirect,
            b.multiDrawPacketEligible, b.cullingEligible, b.cullingIndex);
}
void expectItems(std::span<const mgfx::DrawQueue::Item> a,
                 std::span<const mgfx::DrawQueue::Item> b) {
    expect(a.size() == b.size(), "draw item count differs from ordinary scene submission");
    for (std::size_t i = 0; i < a.size(); ++i)
        expect(sameItem(a[i], b[i]), "cached draw item changed a submission field");
}

struct MaterialLayout {
    VkDevice device = VK_NULL_HANDLE;
    VkDescriptorSetLayout handle = VK_NULL_HANDLE;
    explicit MaterialLayout(mgfx::vk::Context& ctx) : device(ctx.device().logical()) {
        auto builder = mgfx::vk::DescriptorSetLayoutBuilder().addBinding(
            mgfx::pbr::kMaterialScalarsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
        for (const auto& slot : mgfx::pbr::kMaterialTextureSlots) {
            if (slot.state == mgfx::pbr::MaterialTextureSlotState::Implemented) {
                builder.addBinding(slot.binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
            }
        }
        handle = builder.build(device);
    }
    ~MaterialLayout() {
        if (handle != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, handle, nullptr);
    }
};

struct MaterialFixture {
    MaterialLayout layout;
    mgfx::vk::DescriptorAllocator pool;
    mgfx::MaterialLibrary library;
    mgfx::MaterialHandle liveOpaque = mgfx::kInvalidMaterial;
    mgfx::MaterialHandle liveBlend = mgfx::kInvalidMaterial;

    explicit MaterialFixture(mgfx::vk::Context& ctx)
        : layout(ctx),
          pool(ctx, 16, {
              {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 32},
              {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 256}}),
          library(&ctx, &pool, {
              .maxMaterials = 8,
              .materialSetLayout = layout.handle,
              .framesInFlight = 2}) {
        mgfx::pbr::Material opaque{};
        opaque.alphaMode = mgfx::pbr::AlphaMode::Opaque;
        liveOpaque = library.createMaterial(opaque);

        mgfx::pbr::Material blend{};
        blend.alphaMode = mgfx::pbr::AlphaMode::Blend;
        liveBlend = library.createMaterial(blend);

        library.beginFrame(0, 0);
        (void)library.getForDraw(liveOpaque);
        (void)library.getForDraw(liveBlend);
    }
};

mgfx::scene::SceneHandle makeScene(mgfx::vk::Context& ctx,
                                 mgfx::MaterialHandle material,
                                 unsigned chunks = 2,
                                 bool completeChunkCoverage = true) {
    using namespace mgfx;
    scene::SceneHandle source;
    std::array<vk::Vertex, 3> vertices{};
    vertices[0].position = {-1, 0, 0};
    vertices[1].position = {1, 0, 0};
    vertices[2].position = {0, 1, 0};
    std::vector<std::uint32_t> indices;
    std::vector<vk::MeshChunk> ranges;
    scene::SceneHandle::StaticBatch batch;
    batch.meshIndex = batch.materialIndex = 0;
    batch.instanceCount = 2;
    batch.firstInstance = 3;
    batch.castShadows = false;
    batch.bounds = {{0, 0, 0}, 2};
    for (unsigned i = 0; i < chunks; ++i) {
        indices.insert(indices.end(), {0, 1, 2});
        ranges.push_back({i * 3, 3, {{0, .5f, 0}, 2}});
        batch.chunkBounds.push_back({{0, .5f, 0}, 2});
    }
    if (!completeChunkCoverage) indices.insert(indices.end(), {0, 1, 2});
    source.meshes.push_back(std::make_unique<vk::Mesh>(ctx,
        vertices.data(), vertices.size(), indices.data(), indices.size(),
        false, std::move(ranges)));
    source.materials.push_back(material);
    source.staticInstanceBuffer = std::make_shared<vk::Buffer>(ctx,
        16 * sizeof(vk::InstanceData), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        vk::BufferLocation::HostVisible);
    auto* resident = static_cast<vk::InstanceData*>(source.staticInstanceBuffer->mapped());
    for (unsigned i = 0; i < 16; ++i) resident[i] = vk::kIdentityInstance;
    source.staticOpaqueBatches.push_back(batch);
    batch.chunkBounds.clear();
    batch.firstInstance = 7;
    batch.instanceCount = 1;
    batch.castShadows = true;
    source.staticOpaqueBatches.push_back(std::move(batch));
    return source;
}

template<class Exception>
void expectReplayRejection(const mgfx::scene::SceneHandle& source, const char* message) {
    bool rejected = false;
    try { (void)mgfx::scene::countSceneReplayItems(source); }
    catch (const Exception&) { rejected = true; }
    expect(rejected, message);
}

// Compare admission with actual ordinary/cached queue items. Explicit counts
// distinguish equality from deliberate overestimation of suppressed replay.
void expectReplayCount(mgfx::DrawQueue& queue, const mgfx::scene::SceneHandle& source,
                       std::size_t admittedItems, std::size_t submittedItems) {
    using namespace mgfx;
    scene::StaticSceneDrawCache cache(source);
    queue.resetPerFrame(0);
    scene::drawSceneHandle(queue, source);
    const std::vector<DrawQueue::Item> ordinary(queue.items().begin(), queue.items().end());
    expect(ordinary.size() == submittedItems, "replay oracle did not emit the explicit fixture count");
    const auto inspect = [&] {
        const auto cachedItems = cache.cachedItemCount();
        const auto* meshes = source.meshes.data();
        const auto* instances = source.staticInstanceBuffer.get();
        std::size_t count = 0;
        {
            NoAllocation guard;
            count = scene::countSceneReplayItems(source);
        }
        expect(count == admittedItems && count >= queue.items().size(),
               "native replay count differs from the expected pre-cull upper bound");
        expect(cache.cachedItemCount() == cachedItems && source.meshes.data() == meshes &&
                   source.staticInstanceBuffer.get() == instances,
               "replay inspection changed source ownership or cache state");
        expectItems(queue.items(), ordinary);
    };
    inspect(); // Inspector is allocation-free even before the cache is warmed.
    for (unsigned replay = 0; replay < 2; ++replay) {
        queue.resetPerFrame(0);
        queue.drawStaticScene(cache);
        inspect(); // Both cold cache preparation and warm replay use the same oracle.
    }
    queue.resetPerFrame(0); // Release borrowed cache pointers before cache destruction.
}

void testReplayItemCount(mgfx::vk::Context& ctx, MaterialFixture& materials) {
    using namespace mgfx;
    auto source = makeScene(ctx, materials.liveOpaque);
    DrawQueue queue(ctx, 1, 64, &materials.library, nullptr, 16);
    const auto firstBatch = source.staticOpaqueBatches[0];
    expectReplayCount(queue, source, 3, 3); // Two chunks plus one coarse batch.
    source.staticOpaqueBatches[0].chunkBounds.clear();
    expectReplayCount(queue, source, 2, 2); // Coarse batches each count once.
    source.staticOpaqueBatches[0] = firstBatch;

    auto resident = std::move(source.staticInstanceBuffer);
    expectReplayCount(queue, source, 3, 0); // Missing storage suppresses actual static replay.
    source.staticInstanceBuffer = std::move(resident);

    // Static skip rules must match the renderer, rather than inflate admission
    // or dereference unavailable resources. Keep a valid prefix throughout.
    for (unsigned mutation = 0; mutation < 3; ++mutation) {
        auto skipped = firstBatch;
        if (mutation == 0) skipped.meshIndex = std::numeric_limits<std::uint32_t>::max();
        if (mutation == 1) skipped.materialIndex = std::numeric_limits<std::uint32_t>::max();
        if (mutation == 2) skipped.instanceCount = 0;
        source.staticOpaqueBatches.push_back(std::move(skipped));
        expectReplayCount(queue, source, 3, 3);
        source.staticOpaqueBatches.pop_back();
    }
    auto mesh = std::move(source.meshes[0]);
    expectReplayCount(queue, source, 0, 0);
    source.meshes[0] = std::move(mesh);

    scene::SceneHandle::Object object{};
    object.meshIndex = object.materialIndex = 0;
    object.transform = math::mat4(1.0f);
    source.objects.push_back(std::move(object));
    expectReplayCount(queue, source, 5, 5); // One non-batched object emits C chunks.
    source.objects[0].instances.assign(3, vk::kIdentityInstance);
    expectReplayCount(queue, source, 5, 5); // Ordinary K-instance replay still emits C.
    source.objects[0].hasSkinning = true;
    expectReplayCount(queue, source, 9, 9); // Skinned C*K plus the static prefix.
    source.objects[0].instances.clear();
    expectReplayCount(queue, source, 5, 5); // Non-instanced skinning emits C.
    source.objects[0].translucent = true;
    expectReplayCount(queue, source, 5, 3); // Fixture has no translucent pipeline owner.
    source.objects[0].instances.assign(3, vk::kIdentityInstance);
    expectReplayCount(queue, source, 9, 3);

    source.objects[0].staticBatched = true;
    source.objects[0].meshIndex = source.objects[0].materialIndex =
        std::numeric_limits<std::uint32_t>::max();
    expectReplayCount(queue, source, 3, 3); // Retained diagnostic objects are skipped.
    source.objects[0].staticBatched = false;
    source.objects[0].materialIndex = 0;
    expectReplayRejection<std::runtime_error>(source, "invalid dynamic mesh index must reject inspection");
    source.objects[0].meshIndex = 0;
    source.objects[0].materialIndex = std::numeric_limits<std::uint32_t>::max();
    expectReplayRejection<std::runtime_error>(source, "invalid dynamic material index must reject inspection");
    source.objects[0].materialIndex = 0;
    mesh = std::move(source.meshes[0]);
    expectReplayRejection<std::runtime_error>(source, "null dynamic mesh must reject inspection");
    source.meshes[0] = std::move(mesh);
    source.objects.clear();

    auto& batch = source.staticOpaqueBatches[0];
    batch.chunkBounds.pop_back();
    expectReplayRejection<std::invalid_argument>(source, "incomplete static bound inventory must reject");
    batch = firstBatch;
    for (float bad : {std::numeric_limits<float>::quiet_NaN(),
                      std::numeric_limits<float>::infinity(),
                      -std::numeric_limits<float>::infinity()}) {
        for (unsigned axis = 0; axis < 3; ++axis) {
            batch.chunkBounds[0].center[axis] = bad;
            expectReplayRejection<std::invalid_argument>(source, "non-finite static chunk center must reject");
            batch = firstBatch;
        }
        batch.chunkBounds[0].radius = bad;
        expectReplayRejection<std::invalid_argument>(source, "non-finite static chunk radius must reject");
        batch = firstBatch;
    }
    batch.chunkBounds[0].radius = -1.0f;
    expectReplayRejection<std::invalid_argument>(source, "negative static chunk radius must reject");
    batch.chunkBounds[0].radius = 0.0f;
    expectReplayCount(queue, source, 3, 3); // Zero-radius bounds remain representable.
    batch = firstBatch;

    // Inspect the ABI endpoint without submitting an enormous, nonresident
    // instance range or allocating artificial GPU storage for it.
    batch.firstInstance = std::numeric_limits<std::uint32_t>::max();
    batch.instanceCount = 1;
    expect(scene::countSceneReplayItems(source) == 3, "last representable instance index must count");
    batch.instanceCount = 2;
    expectReplayRejection<std::overflow_error>(source, "instance span beyond uint32 must reject inspection");
    batch.instanceCount = 0;
    expect(scene::countSceneReplayItems(source) == 1, "empty instance span must skip before range validation");
    batch = firstBatch;

    auto incomplete = makeScene(ctx, materials.liveOpaque, 2, false);
    expectReplayRejection<std::invalid_argument>(incomplete, "uncovered indexed triangles must reject chunk replay");
    expectReplayCount(queue, source, 3, 3); // Rejected inspections must not damage valid replay.
}

// Use the product floor geometry with a fixture-owned resident batch. This
// exercises submission, not Engine::adopt or environment-owner selection.
mgfx::scene::SceneHandle makeFloorScene(mgfx::vk::Context& ctx,
                                        mgfx::MaterialHandle material,
                                        bool analytic) {
    using namespace mgfx;
    const auto floor = analytic
        ? mdojo::buildRoom01s3AnalyticFloorScene({}, true)
        : mdojo::buildDojoHexFloorScene();
    const auto& cpuMesh = floor.meshes.front();
    std::vector<vk::Vertex> vertices;
    vertices.reserve(cpuMesh.vertices.size());
    for (const auto& v : cpuMesh.vertices)
        vertices.push_back({v.position, v.normal, v.uv, v.color, v.tangent, v.joints, v.weights});

    scene::SceneHandle handle;
    handle.meshes.push_back(std::make_unique<vk::Mesh>(ctx, vertices, cpuMesh.indices));
    handle.materials.push_back(material);
    handle.staticInstanceBuffer = std::make_shared<vk::Buffer>(ctx,
        sizeof(vk::InstanceData), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        vk::BufferLocation::HostVisible);
    handle.staticInstanceBuffer->write(&vk::kIdentityInstance, sizeof(vk::kIdentityInstance));
    scene::SceneHandle::StaticBatch batch{};
    batch.instanceCount = 1;
    batch.bounds = handle.meshes.front()->bounds();
    handle.staticOpaqueBatches.push_back(batch);
    return handle;
}
}

[[gnu::noinline]] void* operator new(std::size_t bytes) {
    if (rejectAllocations) throw std::bad_alloc();
    if (void* p = std::malloc(bytes ? bytes : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
[[gnu::noinline]] void operator delete(void* p) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete[](void* p) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete(void* p, std::size_t) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

int main(int argc, char** argv) {
    try {
        using namespace mgfx;
        vk::Context::CreateInfo info;
        info.appName = "StaticSceneDrawCacheContract";
        info.nativeSurfaceMode = vk::NativeSurfaceMode::None;
        vk::Context ctx(info);
        std::cout << "Device: " << ctx.device().deviceName() << '\n';
        MaterialFixture materials(ctx);
        auto source = makeScene(ctx, materials.liveOpaque);
        scene::StaticSceneDrawCache cache(source);
        DrawQueue queue(ctx, 2, 64, &materials.library, nullptr, 16);
        DrawQueue baseline(ctx, 2, 64, &materials.library, nullptr, 16);

        {
            DrawQueue noLibraryQueue(ctx, 1, 64, nullptr, nullptr, 16);
            scene::StaticSceneDrawCache noLibraryCache(source);
            bool missingLibraryRejected = false;
            try { noLibraryQueue.drawStaticScene(noLibraryCache); }
            catch (const std::invalid_argument&) { missingLibraryRejected = true; }
            expect(missingLibraryRejected && noLibraryCache.cachedItemCount() == 0,
                   "static cache must reject queues without a MaterialLibrary");

            auto invalidMaterialScene = makeScene(ctx, kInvalidMaterial);
            scene::StaticSceneDrawCache invalidMaterialCache(invalidMaterialScene);
            bool invalidMaterialRejected = false;
            try { queue.drawStaticScene(invalidMaterialCache); }
            catch (const std::invalid_argument&) { invalidMaterialRejected = true; }
            expect(invalidMaterialRejected && invalidMaterialCache.cachedItemCount() == 0,
                   "static cache must reject non-live materials");

            auto blendedMaterialScene = makeScene(ctx, materials.liveBlend);
            scene::StaticSceneDrawCache blendedMaterialCache(blendedMaterialScene);
            bool blendedMaterialRejected = false;
            try { queue.drawStaticScene(blendedMaterialCache); }
            catch (const std::invalid_argument&) { blendedMaterialRejected = true; }
            expect(blendedMaterialRejected && blendedMaterialCache.cachedItemCount() == 0,
                   "static cache must reject blended static materials");
        }

        // Rejection must preserve both queued items and the selected arena's
        // allocation cursor. Observe that cursor through real submissions.
        DrawQueue slotQueue(ctx, 2, 64, nullptr, nullptr, 16);
        const std::array instances{vk::kIdentityInstance};
        slotQueue.resetPerFrame(1);
        slotQueue.drawInstanced(*source.meshes[0], kInvalidMaterial, instances);
        const auto selectedArena = slotQueue.items().front().instanceBuf;
        expect(slotQueue.items().front().instanceOffset == 0,
               "selected arena did not start at offset zero");
        for (const std::uint32_t invalidSlot : {std::uint32_t{2},
                                                std::numeric_limits<std::uint32_t>::max()}) {
            const std::vector<DrawQueue::Item> before(slotQueue.items().begin(),
                                                      slotQueue.items().end());
            const auto nextOffset = slotQueue.items().back().instanceOffset + sizeof(vk::InstanceData);
            bool slotRejected = false;
            try { slotQueue.resetPerFrame(invalidSlot); }
            catch (const std::out_of_range&) { slotRejected = true; }
            expect(slotRejected, "invalid frame slot was not rejected");
            expectItems(slotQueue.items(), before);
            slotQueue.drawInstanced(*source.meshes[0], kInvalidMaterial, instances);
            expect(slotQueue.items().back().instanceBuf == selectedArena &&
                       slotQueue.items().back().instanceOffset == nextOffset,
                   "invalid frame slot changed the selected arena or allocation cursor");
        }
        slotQueue.resetPerFrame(0);
        expect(slotQueue.items().empty(), "valid frame reset did not clear the queue");
        slotQueue.drawInstanced(*source.meshes[0], kInvalidMaterial, instances);
        expect(slotQueue.items().front().instanceBuf != selectedArena &&
                   slotQueue.items().front().instanceOffset == 0,
               "valid reset did not select and reset the other arena");
        slotQueue.resetPerFrame(1);
        expect(slotQueue.items().empty(), "valid frame reset did not clear the queue");
        slotQueue.drawInstanced(*source.meshes[0], kInvalidMaterial, instances);
        expect(slotQueue.items().front().instanceBuf == selectedArena &&
                   slotQueue.items().front().instanceOffset == 0,
               "returning to the first arena did not reset its allocation cursor");

        math::mat4 placement{1};
        placement[3] = {2, 3, -4, 1};
        scene::drawSceneHandle(baseline, source, placement);
        {
            NoAllocation guard;
            queue.drawStaticScene(cache, placement); // cold key, preallocated storage
        }
        expect(cache.cachedItemCount() == 3, "static coarse/chunk suffix was not retained");
        expectItems(queue.items(), baseline.items());

        std::vector<DrawQueue::Item> published;
        published.reserve(queue.drawItemCapacity());
        queue.takeItems(published);
        expect(DrawQueue::assignGenericCullingIndices(published) == 3,
               "fixture did not enter actual bound/culling preparation");
        expect(published[0].worldBoundsValid, "fixture did not acquire world bounds");
        queue.resetPerFrame(1);
        {
            NoAllocation guard;
            queue.drawStaticScene(cache, placement);
        }
        expectItems(queue.items(), baseline.items());
        expect(!queue.items()[0].worldBoundsValid &&
                   queue.items()[0].cullingIndex == DrawQueue::Item::kNoCullingIndex,
               "previous frame classification leaked through the cache");

        // Compare production preparation with and without the borrowed cache
        // snapshot. Mutate only copied frame items: the source handle remains
        // immutable for the whole generation.
        const auto comparePreparedBounds = [](DrawQueue::Item cached) {
            expect(cached.staticWorldBounds != nullptr,
                   "fixture did not carry a cached world-bound snapshot");
            auto ordinary = cached;
            ordinary.staticWorldBounds = nullptr;
            math::AffineSphereTransform cachedTransform{}, ordinaryTransform{};
            DrawQueue::prepareItemWorldBounds(cached, cachedTransform);
            DrawQueue::prepareItemWorldBounds(ordinary, ordinaryTransform);
            expect(cached.worldBoundsValid == ordinary.worldBoundsValid &&
                       glm::all(glm::equal(cached.worldBounds.center, ordinary.worldBounds.center)) &&
                       cached.worldBounds.radius == ordinary.worldBounds.radius &&
                       DrawQueue::usesGenericCulling(cached) == DrawQueue::usesGenericCulling(ordinary),
                   "cached world bounds or culling differ from ordinary preparation");
            if (!ordinary.worldBoundsValid) {
                expect(ordinary.worldBounds.radius == 0.0f &&
                           glm::all(glm::equal(ordinary.worldBounds.center, math::vec3(0.0f))) &&
                           !DrawQueue::usesGenericCulling(cached),
                       "invalid world bounds must retain the fail-open sentinel");
            }
        };
        const auto warmItem = queue.items()[0];
        comparePreparedBounds(warmItem);
        auto altered = warmItem;
        altered.groupModel[3][0] += 9.0f;
        comparePreparedBounds(altered);
        altered = warmItem;
        altered.bounds.center.x += 4.0f;
        altered.bounds.radius += 1.0f;
        comparePreparedBounds(altered);
        altered = warmItem;
        altered.bounds.radius = 0.0f;
        comparePreparedBounds(altered);
        altered = warmItem;
        altered.bounds.center.x = std::numeric_limits<float>::quiet_NaN();
        comparePreparedBounds(altered);
        altered = warmItem;
        altered.groupModel[0][0] = std::numeric_limits<float>::infinity();
        comparePreparedBounds(altered);
        altered = warmItem;
        altered.hasSkinning = true;
        comparePreparedBounds(altered);
        altered = warmItem;
        altered.boundsContainWorldWind = true;
        comparePreparedBounds(altered);
        altered = warmItem;
        altered.instanceBuf = VK_NULL_HANDLE;
        comparePreparedBounds(altered);

        // Re-keying overwrites stable snapshot storage while an earlier item
        // still borrows it. Exact keys must make that old item recompute.
        queue.resetPerFrame(0);
        queue.drawStaticScene(cache, placement);
        math::mat4 moved = placement;
        moved[3][0] += 12.0f;
        queue.drawStaticScene(cache, moved);
        expect(queue.items().size() == 6, "re-key fixture lost queued submissions");
        expect(queue.items()[0].staticWorldBounds == queue.items()[3].staticWorldBounds,
               "re-key fixture did not reuse snapshot storage");
        comparePreparedBounds(queue.items()[0]);
        comparePreparedBounds(queue.items()[3]);

        // Compare on the same queue/frame so dynamic arena identities also
        // match. Changing modulation must never modify the cached template.
        const auto checkModulation = [&](scene::StaticSceneDrawCache& candidate,
                                         const scene::SceneHandle& scene,
                                         const math::vec4& tint, float emissive) {
            queue.resetPerFrame(0);
            scene::drawSceneHandle(queue, scene, placement, tint, emissive);
            const std::vector<DrawQueue::Item> expected(queue.items().begin(), queue.items().end());
            queue.resetPerFrame(0);
            queue.drawStaticScene(candidate, placement, tint, emissive);
            expectItems(queue.items(), expected);
        };
        const math::vec4 presentationTint{.5f, .75f, .25f, 1.0f};
        cache.invalidate();
        checkModulation(cache, source, presentationTint, 1.5f); // cold
        expect(cache.cachedItemCount() == 3, "modulated cold submission did not cache");
        checkModulation(cache, source, math::vec4(1.0f), .5f); // warm, emissive only
        checkModulation(cache, source, math::vec4(1.0f), 1.0f); // unmodified template
        cache.invalidate();
        checkModulation(cache, source, math::vec4(1.0f), 0.0f); // cold, emissive only
        expect(cache.cachedItemCount() == 3, "emissive-only cold submission did not cache");
        checkModulation(cache, source, math::vec4(1.0f), 2.0f); // warm, emissive only
        checkModulation(cache, source, presentationTint, 1.0f); // warm, tint only
        checkModulation(cache, source, math::vec4(1.0f), 1.0f); // template remains clean
        cache.invalidate();
        checkModulation(cache, source, presentationTint, 1.0f); // cold, tint only
        checkModulation(cache, source, presentationTint, 1.0f); // warm, tint only

        // Exercise the product's fallback-floor and Room01s3 pulse inputs,
        // including the alpha-only analytic tint, through real submissions.
        const auto savedPlacement = placement;
        const math::mat4 worldFromAuthored = glm::translate(
            math::mat4(1.0f), math::vec3(1.25f, 0.4f, -3.0f));
        placement = worldFromAuthored * mdojo::dojoHexFloorPlacement();
        for (bool analytic : {false, true}) {
            auto floor = makeFloorScene(ctx, materials.liveOpaque, analytic);
            scene::StaticSceneDrawCache floorCache(floor);
            scene::StaticSceneDrawCache uncachedFloor(floor, false);
            const auto peak = mdojo::computeDojoFloorPulse(
                1.5f, true, true, !analytic, false, analytic, false);
            const auto trough = mdojo::computeDojoFloorPulse(
                -1.5f, true, true, !analytic, false, analytic, false);
            const auto neutral = mdojo::computeDojoFloorPulse(
                0.0f, false, true, !analytic, false, analytic, false);
            expect(analytic ? peak.deckTint.a > 1.0f && trough.deckTint.a < 1.0f &&
                                  peak.deckEmissiveScale == 1.0f && trough.deckEmissiveScale == 1.0f
                            : peak.deckTint == math::vec4(1.0f) &&
                                  peak.deckEmissiveScale != trough.deckEmissiveScale,
                   "product floor fixture did not exercise its expected pulse");
            expect(neutral.deckTint == math::vec4(1.0f) && neutral.deckEmissiveScale == 1.0f,
                   "disabled floor animation did not return neutral modulation");
            checkModulation(floorCache, floor, peak.deckTint, peak.deckEmissiveScale); // cold
            expect(floorCache.cachedItemCount() == 1, "product floor did not enter the cache");
            checkModulation(floorCache, floor, trough.deckTint, trough.deckEmissiveScale); // warm
            checkModulation(floorCache, floor, neutral.deckTint, neutral.deckEmissiveScale); // warm
            checkModulation(floorCache, floor, peak.deckTint, peak.deckEmissiveScale); // warm again
            checkModulation(uncachedFloor, floor, trough.deckTint, trough.deckEmissiveScale);
            expect(uncachedFloor.cachedItemCount() == 0, "disabled floor cache retained a template");
            queue.resetPerFrame(0); // discard borrowed cache pointers before floorCache dies
        }
        placement = savedPlacement;

        // Invalid tints must be rejected before a direct item, cache replay,
        // cold key rebuild, or disabled-cache fallback can change the queue.
        scene::StaticSceneDrawCache coldTintCache(source);
        scene::StaticSceneDrawCache warmTintCache(source);
        scene::StaticSceneDrawCache disabledTintCache(source, false);
        queue.resetPerFrame(0);
        queue.drawStaticScene(warmTintCache, placement);
        expect(warmTintCache.cachedItemCount() == 3, "tint fixture did not warm cache");
        math::mat4 otherPlacement = placement;
        otherPlacement[3][0] += 1.0f;
        const std::array badValues{
            std::numeric_limits<float>::quiet_NaN(),
            std::numeric_limits<float>::infinity(),
            -std::numeric_limits<float>::infinity()};
        for (int component = 0; component < 4; ++component) {
            for (float bad : badValues) {
                math::vec4 invalidTint(1.0f);
                invalidTint[component] = bad;
                for (int path = 0; path < 5; ++path) {
                    queue.resetPerFrame(0);
                    queue.draw(*source.meshes[0], kInvalidMaterial,
                               math::mat4(1.0f), math::vec4(1.0f));
                    const std::vector<DrawQueue::Item> prefix(queue.items().begin(),
                                                               queue.items().end());
                    bool tintRejected = false;
                    try {
                        switch (path) {
                            case 0:
                                queue.draw(*source.meshes[0], kInvalidMaterial,
                                           math::mat4(1.0f), invalidTint);
                                break;
                            case 1: queue.drawStaticScene(coldTintCache, placement, invalidTint); break;
                            case 2: queue.drawStaticScene(warmTintCache, placement, invalidTint); break;
                            case 3: queue.drawStaticScene(warmTintCache, otherPlacement, invalidTint); break;
                            case 4: queue.drawStaticScene(disabledTintCache, placement, invalidTint); break;
                        }
                    } catch (const std::invalid_argument&) {
                        tintRejected = true;
                    }
                    expect(tintRejected, "non-finite draw tint was accepted");
                    expectItems(queue.items(), prefix);
                    expect(coldTintCache.cachedItemCount() == 0 &&
                               warmTintCache.cachedItemCount() == 3 &&
                               disabledTintCache.cachedItemCount() == 0,
                           "invalid tint changed static cache state");
                }
            }
        }
        queue.resetPerFrame(0);
        queue.drawStaticScene(warmTintCache, placement);
        expect(warmTintCache.cachedItemCount() == 3 &&
                   queue.items().size() == 3 && queue.items()[0].staticWorldBounds,
               "invalid tint damaged the previous warm cache");
        const math::vec4 finiteTint{-2.0f, 8.0f, 0.25f, 0.5f};
        checkModulation(coldTintCache, source, finiteTint, 1.5f);
        checkModulation(coldTintCache, source, finiteTint, 1.5f);
        checkModulation(disabledTintCache, source, finiteTint, 1.5f);

        // Capture only the scene suffix, even when another producer drew first.
        cache.invalidate();
        queue.resetPerFrame(0);
        scene::drawSceneHandle(queue, source, placement);
        queue.drawStaticScene(cache, placement);
        expect(cache.cachedItemCount() == 3 && queue.items().size() == 6,
               "template retained another producer's prefix");
        queue.resetPerFrame(1);
        placement[0][0] = -2; // changed affine placement, including mirrored scale
        placement[1][0] = .25f;
        baseline.resetPerFrame(1);
        scene::drawSceneHandle(baseline, source, placement);
        {
            NoAllocation guard;
            queue.drawStaticScene(cache, placement);
        }
        expectItems(queue.items(), baseline.items());
        queue.resetPerFrame(0);
        queue.drawStaticScene(cache, placement);
        expectItems(queue.items(), baseline.items());

        DrawQueue small(ctx, 1, 64, &materials.library, nullptr, 3);
        small.drawStaticScene(cache, placement); // a different producer must rebuild
        small.resetPerFrame(0);
        small.drawExternalInstancedBounded(*source.meshes[0], materials.liveOpaque,
            source.staticInstanceBuffer->handle(), 0, 1, {{0, 0, 0}, 2});
        const auto prefix = small.items().front();
        bool rejected = false;
        try { small.drawStaticScene(cache, placement); }
        catch (const DrawCapacityError&) { rejected = true; }
        expect(rejected && small.items().size() == 1 && sameItem(prefix, small.items()[0]),
               "cache hit published a partial over-capacity append");
        expect(cache.cachedItemCount() == 3, "rejected replay corrupted its immutable template");
        math::mat4 changed = placement;
        changed[3][0] += 1;
        rejected = false;
        try { small.drawStaticScene(cache, changed); }
        catch (const DrawCapacityError&) { rejected = true; }
        expect(rejected && cache.cachedItemCount() == 3 && small.items().size() == 1 &&
                   sameItem(prefix, small.items()[0]),
               "capacity rejection changed queued work or discarded the previous template");
        small.resetPerFrame(0);
        small.drawStaticScene(cache, placement);
        expect(cache.cachedItemCount() == 3, "previous cache key was not reusable after capacity failure");
        DrawQueue tooSmall(ctx, 1, 64, &materials.library, nullptr, 2);
        rejected = false;
        try { tooSmall.drawStaticScene(cache, placement); }
        catch (const DrawCapacityError&) { rejected = true; }
        expect(rejected && tooSmall.items().empty() && cache.cachedItemCount() == 3,
               "different producer published a partial scene or discarded the previous template");
        small.resetPerFrame(0);
        small.drawStaticScene(cache, placement);
        expectItems(small.items(), baseline.items());
        for (const auto& item : small.items()) comparePreparedBounds(item);

        // Cold admission must account for the entire chunked scene before
        // touching an existing prefix, not just the first batch that fits.
        scene::StaticSceneDrawCache coldCapacityCache(source);
        DrawQueue coldShort(ctx, 1, 64, &materials.library, nullptr, 3);
        coldShort.drawExternalInstancedBounded(*source.meshes[0], materials.liveOpaque,
            source.staticInstanceBuffer->handle(), 0, 1, {{0, 0, 0}, 2});
        const auto coldPrefix = coldShort.items().front();
        rejected = false;
        try { coldShort.drawStaticScene(coldCapacityCache, placement); }
        catch (const DrawCapacityError&) { rejected = true; }
        expect(rejected && coldShort.items().size() == 1 &&
                   sameItem(coldPrefix, coldShort.items()[0]) &&
                   coldCapacityCache.cachedItemCount() == 0,
               "cold preflight must preserve the prefix and publish no cache");

        DrawQueue exact(ctx, 1, 64, &materials.library, nullptr, 4);
        exact.drawExternalInstancedBounded(*source.meshes[0], materials.liveOpaque,
            source.staticInstanceBuffer->handle(), 0, 1, {{0, 0, 0}, 2});
        const auto exactPrefix = exact.items().front();
        exact.drawStaticScene(coldCapacityCache, placement);
        expect(exact.items().size() == 4 && sameItem(exactPrefix, exact.items()[0]) &&
                   coldCapacityCache.cachedItemCount() == 3,
               "exact-fit cold submission must retain the prefix and complete scene");
        expectItems(std::span(exact.items()).subspan(1), baseline.items());
        for (const auto& item : std::span(exact.items()).subspan(1)) comparePreparedBounds(item);

        // A successful replacement after rejection must still produce the
        // ordinary scene and world bounds for the new placement.
        small.resetPerFrame(0);
        baseline.resetPerFrame(0);
        scene::drawSceneHandle(baseline, source, changed);
        small.drawStaticScene(cache, changed);
        expectItems(small.items(), baseline.items());
        for (const auto& item : small.items()) comparePreparedBounds(item);

        auto dynamic = makeScene(ctx, materials.liveOpaque);
        scene::SceneHandle::Object object{};
        object.meshIndex = object.materialIndex = 0;
        object.transform = math::mat4(1);
        object.hasSkinning = true;
        object.baseColorTint = math::vec4(.4f, .6f, .8f, 1.0f);
        object.instances.assign(2, vk::kIdentityInstance);
        dynamic.objects.push_back(std::move(object));
        scene::StaticSceneDrawCache dynamicCache(dynamic);
        checkModulation(dynamicCache, dynamic, presentationTint, 1.5f);
        checkModulation(dynamicCache, dynamic, math::vec4(1.0f), .5f);
        checkModulation(dynamicCache, dynamic, math::vec4(1.0f), 1.0f);
        queue.resetPerFrame(0);
        queue.drawStaticScene(dynamicCache, placement);
        expect(dynamicCache.cachedItemCount() == 0 && queue.items().back().hasSkinning,
               "dynamic scene was captured into a static template");
        const auto arena0 = queue.items().back().instanceBuf;
        queue.resetPerFrame(1);
        queue.drawStaticScene(dynamicCache, placement);
        expect(arena0 != queue.items().back().instanceBuf,
               "dynamic fallback reused a prior frame's instance arena");
        auto windy = makeScene(ctx, materials.liveOpaque);
        windy.staticOpaqueBatches[0].windSway = true;
        scene::StaticSceneDrawCache windCache(windy);
        queue.resetPerFrame(0);
        queue.drawStaticScene(windCache, placement);
        expect(windCache.cachedItemCount() == 0, "wind scene became a static template");
        scene::StaticSceneDrawCache disabled(source, false);
        checkModulation(disabled, source, presentationTint, 1.5f);
        checkModulation(disabled, source, math::vec4(1.0f), .5f);
        queue.resetPerFrame(0);
        queue.drawStaticScene(disabled, placement);
        expect(disabled.cachedItemCount() == 0, "disabled cache retained submissions");
        placement[0][0] = std::numeric_limits<float>::quiet_NaN();
        queue.resetPerFrame(0);
        queue.drawStaticScene(cache, placement);
        expect(cache.cachedItemCount() == 0, "nonfinite placement was retained");

        testReplayItemCount(ctx, materials);

        if (argc > 1 && std::string_view(argv[1]) == "--benchmark") {
            auto large = makeScene(ctx, materials.liveOpaque, 48);
            scene::StaticSceneDrawCache largeCache(large);
            DrawQueue probe(ctx, 1, 64, &materials.library, nullptr, 64);
            probe.drawStaticScene(largeCache);
            constexpr unsigned loops = 30000;
            const auto measure = [&](bool cached) {
                const auto start = std::chrono::steady_clock::now();
                NoAllocation guard;
                for (unsigned i = 0; i < loops; ++i) {
                    probe.resetPerFrame(0);
                    if (cached) probe.drawStaticScene(largeCache);
                    else scene::drawSceneHandle(probe, large);
                }
                return std::chrono::duration<double, std::nano>(
                    std::chrono::steady_clock::now() - start).count() / loops;
            };
            for (unsigned pair = 0; pair < 3; ++pair) {
                const double first = measure(pair % 2 == 0);
                const double second = measure(pair % 2 != 0);
                std::cout << "CPU submission ns/call (49 items): cached="
                          << (pair % 2 == 0 ? first : second) << " ordinary="
                          << (pair % 2 == 0 ? second : first) << '\n';
            }
        }
        std::cout << "PASS: " << checks << " static scene submission checks\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
