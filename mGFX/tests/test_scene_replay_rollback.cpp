// Exercise the complete production DrawQueue and canonical SceneDraw replay
// against host-visible buffer doubles. This fixture does not execute Vulkan.
#include "mgfx/DrawQueue.h"
#include "mgfx/scene/SceneDraw.h"
#include "mgfx/scene/SceneReplayItemCount.h"
#include "mgfx/scene/StaticSceneDrawCache.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Mesh.h"

#include <array>
#include <cstring>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace mgfx::vk {
Buffer::Buffer(Context& ctx, VkDeviceSize size, VkBufferUsageFlags usage, BufferLocation location, bool)
    : m_ctx(&ctx), m_buffer(reinterpret_cast<VkBuffer>(this)), m_size(size), m_usage(usage),
      m_location(location), m_mapped(::operator new(static_cast<std::size_t>(size))) {}
Buffer::~Buffer() { ::operator delete(m_mapped); }
Image::~Image() = default;
Mesh::Mesh(Context&, Buffer* vbo, Buffer* ibo, std::size_t vertices, std::size_t indices,
           std::vector<MeshChunk> chunks)
    : m_vboRef(vbo), m_iboRef(ibo), m_vertexCount(static_cast<std::uint32_t>(vertices)),
      m_indexCount(static_cast<std::uint32_t>(indices)), m_chunks(std::move(chunks)) {}
}
namespace mgfx {
// The replay validates the resident static batch's frozen material. The actual
// submission, ordering, queue capacities, copying and rollback are production.
MaterialLibrary::MaterialLibrary(vk::Context*, vk::DescriptorAllocator*, const MaterialLibraryConfig&) {
    m_materials.emplace_back();
    m_materials.back().refCount = 1;
}
MaterialLibrary::~MaterialLibrary() = default;
const MaterialEntry& MaterialLibrary::getForDraw(MaterialHandle h) { return m_materials.at(h); }
const MaterialEntry& MaterialLibrary::get(MaterialHandle h) { return m_materials.at(h); }
void MaterialLibrary::releaseMaterial(MaterialHandle) noexcept {}
}
namespace {
using namespace mgfx;
constexpr VkDeviceSize stride = sizeof(vk::InstanceData);
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }

vk::InstanceData instance(float marker) {
    auto value = vk::kIdentityInstance;
    value.model[3].x = marker;
    value.baseColorTint = math::vec4(marker, marker + 1, marker + 2, 1);
    return value;
}

struct Setup {
    vk::Context context;
    MaterialLibrary materials{&context, nullptr, {}};
    scene::SceneHandle source;
    scene::StaticSceneDrawCache cache;

    explicit Setup(std::size_t laterInstances)
        : source(makeSource(context, laterInstances)), cache(source) {}

    static scene::SceneHandle makeSource(vk::Context& context, std::size_t laterInstances) {
        scene::SceneHandle s;
        const math::BoundingSphere bounds{math::vec3(0), 1};
        s.meshes.push_back(std::make_unique<vk::Mesh>(context, nullptr, nullptr, 3, 3,
            std::vector<vk::MeshChunk>{{0, 3, bounds}}));
        s.materials.push_back(0);
        s.staticInstanceBuffer = std::make_shared<vk::Buffer>(context, stride,
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::BufferLocation::HostVisible);
        scene::SceneHandle::StaticBatch batch{};
        batch.instanceCount = 1;
        batch.bounds = bounds;
        s.staticOpaqueBatches.push_back(batch);
        scene::SceneHandle::Object resident{};
        resident.transform = math::mat4(1);
        resident.staticBatched = true;
        s.objects.push_back(resident);
        scene::SceneHandle::Object first{};
        first.transform = math::mat4(1);
        first.instances.push_back(instance(3));
        s.objects.push_back(first);
        scene::SceneHandle::Object later{};
        later.transform = math::mat4(1);
        later.instances.assign(laterInstances, instance(5));
        s.objects.push_back(later);
        return s;
    }
};

const std::uint8_t* mapped(VkBuffer handle) {
    return static_cast<const std::uint8_t*>(reinterpret_cast<const vk::Buffer*>(handle)->mapped());
}

void expectFailure(DrawQueue& q, Setup& s, DrawCapacityStage stage,
                   std::uint64_t requested, std::uint64_t available) {
    try {
        q.drawStaticScene(s.cache, math::mat4(1));
        throw std::runtime_error("fallback unexpectedly succeeded");
    } catch (const DrawCapacityError& e) {
        const auto& failure = e.failure();
        check(failure.stage == stage && failure.requested == requested &&
              failure.available == available &&
              std::string_view(failure.operation) == "DrawQueue::drawInstanced",
              "fallback did not propagate the original capacity error");
    }
}

void failedReplay(DrawCapacityStage stage, std::uint32_t frame) {
    const bool itemFailure = stage == DrawCapacityStage::SubmissionItems;
    Setup s(itemFailure ? 1 : 2);
    const std::uint32_t arenaCapacity = itemFailure ? 8 : 3;
    const std::uint32_t itemCapacity = itemFailure ? 3 : 8;
    DrawQueue q(s.context, 2, arenaCapacity, &s.materials, nullptr, itemCapacity);
    q.resetPerFrame(frame);
    const std::array initial{instance(1)};
    q.drawInstanced(*s.source.meshes[0], 0, initial);
    check(q.items().size() == 1 && q.items()[0].instanceOffset == 0, "seed submission missing");
    const auto before = q.items()[0];
    std::array<std::uint8_t, sizeof(vk::InstanceData)> bytes{};
    std::memcpy(bytes.data(), mapped(before.instanceBuf), bytes.size());

    const unsigned attempts = itemFailure ? 4 : 2;
    for (unsigned i = 0; i < attempts; ++i) {
        expectFailure(q, s, stage, itemFailure ? 1 : 2 * stride,
                      itemFailure ? 0 : stride);
        check(q.items().size() == 1 && q.items()[0].mesh == before.mesh &&
              q.items()[0].material == before.material && q.items()[0].instanceBuf == before.instanceBuf &&
              q.items()[0].instanceOffset == before.instanceOffset &&
              q.items()[0].instanceCount == before.instanceCount,
              "fallback rollback changed the retained item");
        check(std::memcmp(mapped(before.instanceBuf), bytes.data(), bytes.size()) == 0,
              "fallback rollback changed retained instance bytes");
    }
    // A one-instance probe exposes the exact next offset, including in the
    // missing-rewind control. Then fill the remainder to prove full capacity.
    const std::array probe{instance(8)};
    q.drawInstanced(*s.source.meshes[0], 0, probe);
    check(q.items().size() == 2 && q.items().back().instanceOffset == stride,
          "fallback failure leaked instance bytes");
    check(q.items().back().instanceBuf == before.instanceBuf &&
          std::memcmp(mapped(before.instanceBuf) + stride, probe.data(), stride) == 0,
          "subsequent draw did not reuse restored offset");
    const std::vector<vk::InstanceData> fill(arenaCapacity - 2, instance(9));
    q.drawInstanced(*s.source.meshes[0], 0, fill);
    check(q.items().back().instanceOffset == 2 * stride &&
          std::memcmp(mapped(before.instanceBuf) + 2 * stride, fill.data(), fill.size() * stride) == 0,
          "subsequent draw did not fill restored arena");
}

void successfulReplay() {
    Setup s(1);
    DrawQueue q(s.context, 1, 4, &s.materials, nullptr, 5);
    const std::array initial{instance(1)};
    q.drawInstanced(*s.source.meshes[0], 0, initial);
    q.drawStaticScene(s.cache, math::mat4(1));
    check(q.items().size() == 4 && q.items()[1].instanceBuf == s.source.staticInstanceBuffer->handle() &&
          q.items()[2].instanceOffset == stride && q.items()[3].instanceOffset == 2 * stride,
          "successful mixed replay lost static or dynamic submissions");
    const std::array last{instance(7)};
    q.drawInstanced(*s.source.meshes[0], 0, last);
    check(q.items().back().instanceOffset == 3 * stride,
          "successful fallback failed to consume instance bytes");
}

void staticObjectPreflight() {
    vk::Context context;
    MaterialLibrary materials{&context, nullptr, {}};
    scene::SceneHandle source;
    const math::BoundingSphere bounds{math::vec3(0), 1};
    for (std::uint32_t i = 0; i < 5; ++i) {
        source.meshes.push_back(std::make_unique<vk::Mesh>(context, nullptr, nullptr, 3, 3,
            std::vector<vk::MeshChunk>{{0, 3, bounds}}));
        scene::StaticReplayBatch batch{};
        batch.meshIndex = i;
        batch.firstInstance = i * 3;
        batch.instanceCount = i + 1;
        batch.bounds = bounds;
        batch.windSway = (i % 2) != 0;
        batch.castShadows = (i % 2) == 0;
        source.staticOpaqueBatches.push_back(batch);
    }
    source.materials.push_back(0);
    source.staticInstanceBuffer = std::make_shared<vk::Buffer>(context, 32 * stride,
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::BufferLocation::HostVisible);
    scene::SceneReplayObject object{};
    object.transform = math::mat4(1);
    object.staticBatched = true;
    object.firstStaticBatch = 1;
    object.staticBatchCount = 3;
    source.objects.push_back(object);

    DrawQueue q(context, 1, 4, &materials, nullptr, 16);
    const std::array sentinel{instance(7)};
    q.drawInstanced(*source.meshes[0], 0, sentinel);
    check(q.items().size() == 1, "static preflight sentinel missing");
    const auto before = q.items()[0];
    std::array<std::uint8_t, sizeof(vk::InstanceData)> bytes{};
    std::memcpy(bytes.data(), mapped(before.instanceBuf), bytes.size());
    const auto unchanged = [&] {
        check(q.items().size() == 1, "static object preflight submitted partial object");
        const auto& item = q.items()[0];
        check(item.mesh == before.mesh && item.material == before.material &&
              item.instanceBuf == before.instanceBuf && item.instanceOffset == before.instanceOffset &&
              item.instanceCount == before.instanceCount && item.firstInstance == before.firstInstance &&
              item.groupModel == before.groupModel && item.baseColorTint == before.baseColorTint &&
              item.featureFlags == before.featureFlags && item.extraData == before.extraData &&
              std::memcmp(mapped(before.instanceBuf) + before.instanceOffset, bytes.data(), bytes.size()) == 0,
              "static preflight changed the sentinel item or payload");
    };
    const auto rejected = [&] {
        const bool accepted = scene::drawSceneObject(q, source, 0);
        unchanged();
        check(!accepted, "invalid static object was accepted");
    };

    // Test the late batch first, so a missing whole-object preflight exposes
    // partial submission before a return-value check can mask it.
    for (const std::size_t index : {std::size_t{3}, std::size_t{2}, std::size_t{1}}) {
        auto& batch = source.staticOpaqueBatches[index];
        const auto original = batch;
        // Keep the first control case safe even when basic preflight is
        // removed: a zero-count native draw is a no-op, not an invalid access.
        batch.instanceCount = 0;
        rejected();
        batch = original;
        batch.meshIndex = static_cast<std::uint32_t>(source.meshes.size());
        rejected();
        batch = original;
        batch.materialIndex = static_cast<std::uint32_t>(source.materials.size());
        rejected();
        batch = original;
        auto mesh = std::move(source.meshes[batch.meshIndex]);
        rejected();
        source.meshes[batch.meshIndex] = std::move(mesh);
        batch = original;
    }
    auto buffer = std::move(source.staticInstanceBuffer);
    rejected();
    source.staticInstanceBuffer = std::move(buffer);
    source.objects[0].staticBatchCount = 0;
    rejected();
    source.objects[0].firstStaticBatch = source.staticOpaqueBatches.size() + 1;
    source.objects[0].staticBatchCount = 1;
    rejected();
    source.objects[0].firstStaticBatch = 1;
    source.objects[0].staticBatchCount = std::numeric_limits<std::size_t>::max();
    rejected();
    source.objects[0].staticBatchCount = 3;
    check(!scene::drawSceneObject(q, source, source.objects.size()), "invalid object was accepted");
    unchanged();

    // A malformed batch outside the object's range must not block its replay.
    source.staticOpaqueBatches[0].instanceCount = 0;
    math::mat4 placement(1);
    placement[3] = math::vec4(4, 5, 6, 1);
    const math::vec4 tint(0.25f, 0.5f, 0.75f, 1);
    ArcLengthPulseParams pulse{};
    pulse.wavePhase = 0.25f;
    pulse.pulseAmplitude = 0.5f;
    pulse.solitonWidth = 0.25f;
    check(scene::drawSceneObject(q, source, 0, placement, tint, 2.0f, true, pulse),
          "repaired static object was rejected");
    check(q.items().size() == 4, "repaired static object emitted wrong batch count");
    for (std::size_t i = 1; i <= 3; ++i) {
        const auto& item = q.items()[i];
        const auto& batch = source.staticOpaqueBatches[i];
        const auto flags = pbr::kFeatureFlagEmissiveScale | pbr::kFeatureFlagArcLengthPulse |
            (batch.windSway ? pbr::kFeatureFlagWindSway : 0u) |
            (batch.castShadows ? 0u : pbr::kFeatureFlagNoShadows);
        check(item.mesh == source.meshes[i].get() && item.material == 0 &&
              item.instanceBuf == source.staticInstanceBuffer->handle() && item.instanceOffset == 0 &&
              item.firstInstance == batch.firstInstance && item.instanceCount == batch.instanceCount &&
              item.groupModel == placement && item.baseColorTint == tint &&
              item.renderMode == pbr::RenderMode::Full && !item.hasSkinning &&
              item.featureFlags == flags && item.extraData == math::vec4(0.25f, 0.5f, 8.0f, 2.0f),
              "repaired static object changed batch order, range or options");
    }

    // Whole-scene replay retains its per-batch skip semantics.
    source.staticOpaqueBatches[2].materialIndex = static_cast<std::uint32_t>(source.materials.size());
    DrawQueue whole(context, 1, 4, &materials, nullptr, 16);
    scene::drawSceneHandle(whole, source);
    check(whole.items().size() == 3, "whole-scene replay did not skip malformed batches");
    const std::array<std::size_t, 3> expected{1, 3, 4};
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto index = expected[i];
        check(whole.items()[i].mesh == source.meshes[index].get() &&
              whole.items()[i].firstInstance == source.staticOpaqueBatches[index].firstInstance &&
              whole.items()[i].instanceCount == source.staticOpaqueBatches[index].instanceCount,
              "whole-scene replay changed valid batch order or range");
    }
}

void coldReplayBudget() {
    vk::Context context;
    MaterialLibrary materials{&context, nullptr, {}};
    scene::SceneHandle source;
    const math::BoundingSphere bounds{math::vec3(0), 1};
    source.meshes.push_back(std::make_unique<vk::Mesh>(context, nullptr, nullptr, 4, 6,
        std::vector<vk::MeshChunk>{{0, 3, bounds}, {3, 3, bounds}}));
    source.meshes.push_back(std::make_unique<vk::Mesh>(context, nullptr, nullptr, 3, 3,
        std::vector<vk::MeshChunk>{{0, 3, bounds}}));
    // A separate mesh with a gap makes chunk count alone insufficient proof.
    source.meshes.push_back(std::make_unique<vk::Mesh>(context, nullptr, nullptr, 4, 6,
        std::vector<vk::MeshChunk>{{0, 3, bounds}, {4, 2, bounds}}));
    source.materials.push_back(0);
    source.staticInstanceBuffer = std::make_shared<vk::Buffer>(context, 8 * stride,
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::BufferLocation::HostVisible);

    scene::StaticReplayBatch coarse{};
    coarse.meshIndex = 1;
    coarse.instanceCount = 1;
    coarse.bounds = bounds;
    source.staticOpaqueBatches.push_back(coarse);
    scene::StaticReplayBatch chunked{};
    chunked.instanceCount = 2;
    chunked.firstInstance = 1;
    chunked.bounds = bounds;
    chunked.chunkBounds = {bounds, bounds};
    source.staticOpaqueBatches.push_back(chunked);

    scene::SceneReplayObject rigid{};
    rigid.meshIndex = 0;
    rigid.materialIndex = 0;
    rigid.transform = math::mat4(1);
    source.objects.push_back(rigid);
    auto instanced = rigid;
    instanced.instances = {instance(2), instance(3)};
    source.objects.push_back(instanced);
    // 1 coarse + 2 static chunks + 2 rigid chunks + 2 instance chunks.
    check(scene::countSceneReplayItems(source) == 7, "scene replay baseline budget differs");
    auto skinned = rigid;
    skinned.hasSkinning = true;
    skinned.instances = {instance(4), instance(5), instance(6)};
    source.objects.push_back(skinned);
    // Two chunks, one item per each of three skinned instances: 7 + 6.
    check(scene::countSceneReplayItems(source) == 13,
          "scene replay budget undercounted skinned instances");

    // Cold rejection happens before any public replay or queue publication.
    const auto expectInvalid = [&] {
        bool rejected = false;
        try { (void)scene::countSceneReplayItems(source); }
        catch (const std::invalid_argument&) { rejected = true; }
        check(rejected, "scene replay budget accepted malformed static chunks");
    };
    auto& batch = source.staticOpaqueBatches[1];
    batch.firstInstance = std::numeric_limits<std::uint32_t>::max();
    bool overflowRejected = false;
    try { (void)scene::countSceneReplayItems(source); }
    catch (const std::overflow_error&) { overflowRejected = true; }
    check(overflowRejected, "scene replay budget accepted overflowing instance range");
    batch = chunked;
    batch.chunkBounds.pop_back();
    expectInvalid();
    batch = chunked;
    batch.meshIndex = 2;
    expectInvalid();
    batch = chunked;
    batch.chunkBounds[1].center.x = std::numeric_limits<float>::quiet_NaN();
    expectInvalid();
    batch = chunked;
    batch.chunkBounds[1].radius = -1.0f;
    expectInvalid();
    batch = chunked;
    const auto expectInvalidObject = [&] {
        bool rejected = false;
        try { (void)scene::countSceneReplayItems(source); }
        catch (const std::runtime_error&) { rejected = true; }
        check(rejected, "scene replay budget accepted an invalid dynamic resource");
    };
    source.objects[0].meshIndex = static_cast<std::uint32_t>(source.meshes.size());
    expectInvalidObject();
    source.objects[0].meshIndex = 0;
    source.objects[0].materialIndex = static_cast<std::uint32_t>(source.materials.size());
    expectInvalidObject();
    source.objects[0].materialIndex = 0;
    auto missingMesh = std::move(source.meshes[0]);
    expectInvalidObject();
    source.meshes[0] = std::move(missingMesh);

    const auto replayCount = [&] {
        DrawQueue queue(context, 1, 16, &materials, nullptr, 32);
        const std::array sentinel{instance(1)};
        queue.drawInstanced(*source.meshes[1], 0, sentinel);
        check(queue.items().size() == 1, "scene replay budget sentinel missing");
        const auto before = queue.items()[0];
        scene::drawSceneHandle(queue, source);
        check(queue.items()[0].mesh == before.mesh && queue.items()[0].instanceBuf == before.instanceBuf &&
              queue.items()[0].instanceOffset == before.instanceOffset,
              "scene replay budget changed sentinel item");
        return queue.items().size() - 1;
    };
    const auto count = scene::countSceneReplayItems(source);
    check(replayCount() == 13 && count == 13, "scene replay budget differs from queue submission");

    // These cases intentionally remain upper bounds because the counter does
    // not depend on a particular queue's buffer or translucent pipeline.
    auto staticBuffer = std::move(source.staticInstanceBuffer);
    check(scene::countSceneReplayItems(source) == 13 && replayCount() == 10,
          "missing static buffer upper bound differs");
    source.staticInstanceBuffer = std::move(staticBuffer);
    auto translucent = rigid;
    translucent.translucent = true;
    source.objects.push_back(translucent);
    check(scene::countSceneReplayItems(source) == 15 && replayCount() == 13,
          "disabled translucent pipeline upper bound differs");
}

void sourceRangeReplay() {
    vk::Context context;
    MaterialLibrary materials{&context, nullptr, {}};
    scene::SceneHandle source;
    const math::BoundingSphere bounds{math::vec3(0), 1};
    for (unsigned i = 0; i < 4; ++i)
        source.meshes.push_back(std::make_unique<vk::Mesh>(context, nullptr, nullptr, 3, 3,
            std::vector<vk::MeshChunk>{{0, 3, bounds}}));
    source.materials.push_back(0);
    source.staticInstanceBuffer = std::make_shared<vk::Buffer>(context, 8 * stride,
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::BufferLocation::HostVisible);
    for (unsigned i = 0; i < 2; ++i) {
        scene::StaticReplayBatch batch{};
        batch.meshIndex = i + 1;
        batch.firstInstance = i;
        batch.instanceCount = i + 1;
        batch.bounds = bounds;
        source.staticOpaqueBatches.push_back(batch);
    }
    scene::SceneReplayObject rigid{};
    rigid.meshIndex = 0;
    rigid.materialIndex = 0;
    rigid.transform = math::mat4(1);
    rigid.transform[3].x = 2;
    rigid.baseColorTint = math::vec4(0.5f);
    rigid.temporalObject = {17, 3};
    rigid.sourceObjectIndex = 2;
    source.objects.push_back(rigid);
    auto resident = rigid;
    resident.sourceObjectIndex = 5;
    resident.staticBatched = true;
    resident.staticBatchCount = 2;
    source.objects.push_back(resident);
    auto instanced = rigid;
    instanced.meshIndex = 2;
    instanced.sourceObjectIndex = 9;
    instanced.instances = {instance(3), instance(4)};
    source.objects.push_back(instanced);
    auto merged = resident;
    merged.sourceObjectIndex = 12;
    merged.staticBatchCount = 0;
    source.objects.push_back(merged);
    auto last = rigid;
    last.meshIndex = 3;
    last.sourceObjectIndex = std::numeric_limits<std::size_t>::max();
    source.objects.push_back(last);

    DrawQueue queue(context, 1, 8, &materials, nullptr, 16);
    const std::array sentinel{instance(7)};
    const auto seed = [&] {
        queue.resetPerFrame(0);
        queue.drawInstanced(*source.meshes[3], 0, sentinel);
    };
    seed();
    const auto before = queue.items()[0];
    const auto unchanged = [&] {
        check(queue.items().size() == 1, "source range preflight submitted partial selection");
        const auto& item = queue.items()[0];
        check(item.mesh == before.mesh && item.instanceBuf == before.instanceBuf &&
              item.instanceOffset == before.instanceOffset && item.instanceCount == 1 &&
              std::memcmp(mapped(item.instanceBuf) + item.instanceOffset,
                          sentinel.data(), sizeof(vk::InstanceData)) == 0,
              "source range replay changed sentinel data");
    };
    const auto invalidStaticBudget = [&](std::size_t first, std::size_t count) {
        bool rejected = false;
        try { (void)scene::countSceneSourceRangeItems(source, first, count); }
        catch (const std::invalid_argument&) { rejected = true; }
        check(rejected, "source range budget accepted an unavailable static selection");
        unchanged();
    };
    // With the range-preflight control removed, the late merged object has
    // zero batches: earlier writes are observable without an invalid access.
    invalidStaticBudget(2, 11);
    const bool mergedAccepted = scene::drawSceneSourceRange(queue, source, 2, 11);
    unchanged();
    check(!mergedAccepted, "source range accepted a merged static object");
    // A valid rigid object precedes the invalid selected dynamic object.
    source.objects[2].meshIndex = static_cast<std::uint32_t>(source.meshes.size());
    bool invalidDynamicBudget = false;
    try { (void)scene::countSceneSourceRangeItems(source, 2, 8); }
    catch (const std::runtime_error&) { invalidDynamicBudget = true; }
    check(invalidDynamicBudget, "source range budget accepted an invalid dynamic resource");
    const bool invalid = scene::drawSceneSourceRange(queue, source, 2, 8);
    unchanged();
    check(!invalid, "source range accepted an invalid selected object");
    source.objects[2] = instanced;
    source.staticOpaqueBatches[1].instanceCount = 0;
    invalidStaticBudget(2, 8);
    check(!scene::drawSceneSourceRange(queue, source, 2, 8),
          "source range accepted an invalid selected static batch");
    unchanged();
    source.staticOpaqueBatches[1].instanceCount = 2;
    source.objects[1].staticBatchCount = std::numeric_limits<std::size_t>::max();
    invalidStaticBudget(2, 8);
    source.objects[1].staticBatchCount = 2;
    source.staticOpaqueBatches[1].firstInstance = std::numeric_limits<std::uint32_t>::max();
    bool invalidInstanceRange = false;
    try { (void)scene::countSceneSourceRangeItems(source, 2, 8); }
    catch (const std::overflow_error&) { invalidInstanceRange = true; }
    check(invalidInstanceRange, "source range budget accepted overflowing instance range");
    unchanged();
    source.staticOpaqueBatches[1].firstInstance = 1;
    auto buffer = std::move(source.staticInstanceBuffer);
    invalidStaticBudget(2, 8);
    check(!scene::drawSceneSourceRange(queue, source, 2, 8),
          "source range accepted missing selected instance storage");
    unchanged();
    source.staticInstanceBuffer = std::move(buffer);
    check(scene::countSceneSourceRangeItems(source, 3, 2) == 0 &&
          scene::countSceneSourceRangeItems(source, 5, 0) == 0,
          "empty source selection had a nonzero budget");
    check(scene::drawSceneSourceRange(queue, source, 3, 2) &&
          scene::drawSceneSourceRange(queue, source, 5, 0), "empty source selection failed");
    unchanged();

    // Unrelated invalid records and merged objects are outside this window.
    source.objects[4].meshIndex = static_cast<std::uint32_t>(source.meshes.size());
    math::mat4 placement(1);
    placement[3].y = 5;
    const math::vec4 tint(0.25f, 0.5f, 0.75f, 1);
    ArcLengthPulseParams pulse{0.25f, 0.5f, 0.25f};
    check(scene::countSceneSourceRangeItems(source, 2, 8) == 4,
          "source range replay budget mismatch");
    check(scene::drawSceneSourceRange(queue, source, 2, 8, placement, tint, 2, false, pulse),
          "valid source range was rejected");
    check(queue.items().size() == 5, "source range emitted wrong object or batch count");
    const std::array<unsigned, 4> meshes{0, 1, 2, 2};
    for (std::size_t i = 0; i < meshes.size(); ++i) {
        const auto& item = queue.items()[i + 1];
        const bool isStatic = i == 1 || i == 2;
        check(item.mesh == source.meshes[meshes[i]].get() && item.material == 0 &&
              item.groupModel == (isStatic ? placement : placement * rigid.transform) &&
              item.baseColorTint == (isStatic ? tint : tint * rigid.baseColorTint) &&
              item.featureFlags == (pbr::kFeatureFlagNoShadows | pbr::kFeatureFlagEmissiveScale |
                                    pbr::kFeatureFlagArcLengthPulse) &&
              item.extraData == math::vec4(0.25f, 0.5f, 8, 2),
              "source range changed order, transform, tint or options");
        if (isStatic)
            check(item.instanceBuf == source.staticInstanceBuffer->handle() &&
                  item.firstInstance == i - 1 && item.instanceCount == i,
                  "source range changed resident instance range");
    }
    check(queue.items()[1].temporalObject == rigid.temporalObject &&
          queue.items()[4].instanceCount == 2, "source range lost dynamic replay semantics");

    seed();
    source.objects[4] = last;
    check(scene::countSceneSourceRangeItems(source, 13, std::numeric_limits<std::size_t>::max()) == 1 &&
          scene::countSceneSourceRangeItems(source, std::numeric_limits<std::size_t>::max(), 1) == 1,
          "maximum source ordinal budget differs");
    check(scene::drawSceneSourceRange(queue, source, 13, std::numeric_limits<std::size_t>::max()) &&
          queue.items().size() == 2 && queue.items()[1].mesh == source.meshes[3].get(),
          "overflowing source window lost maximum source ordinal");
    seed();
    check(scene::drawSceneSourceRange(queue, source, std::numeric_limits<std::size_t>::max(), 1) &&
          queue.items().size() == 2 && queue.items()[1].mesh == source.meshes[3].get(),
          "maximum source ordinal selection failed");

    // Shared skin multiplicity counts selected work, not all retained objects.
    auto skinned = instanced;
    skinned.sourceObjectIndex = 10;
    skinned.hasSkinning = true;
    skinned.instances = {instance(4), instance(5), instance(6)};
    source.objects.insert(source.objects.begin() + 3, skinned);
    // An unrelated malformed static range must not enter selection admission.
    auto unrelated = source.staticOpaqueBatches[1];
    unrelated.firstInstance = std::numeric_limits<std::uint32_t>::max();
    source.staticOpaqueBatches.push_back(unrelated);
    seed();
    check(scene::countSceneSourceRangeItems(source, 2, 9) == 7 &&
          scene::drawSceneSourceRange(queue, source, 2, 9) && queue.items().size() == 8,
          "selected skinned replay budget differs from queue output");
    auto translucent = rigid;
    translucent.sourceObjectIndex = 11;
    translucent.translucent = true;
    source.objects.insert(source.objects.begin() + 4, translucent);
    seed();
    check(scene::countSceneSourceRangeItems(source, 11, 1) == 1 &&
          scene::drawSceneSourceRange(queue, source, 11, 1) && queue.items().size() == 1,
          "selected translucent budget lost its conservative upper bound");
    scene::SceneHandle empty;
    check(scene::countSceneSourceRangeItems(empty, 0, std::numeric_limits<std::size_t>::max()) == 0,
          "empty handle source range budget differs");
}

void replayCost() {
    vk::Context context;
    MaterialLibrary materials{&context, nullptr, {}};
    scene::SceneHandle source;
    const math::BoundingSphere bounds{math::vec3(0), 1};
    source.meshes.push_back(std::make_unique<vk::Mesh>(context, nullptr, nullptr, 4, 6,
        std::vector<vk::MeshChunk>{{0, 3, bounds}, {3, 3, bounds}}));
    source.meshes.push_back(std::make_unique<vk::Mesh>(context, nullptr, nullptr, 0, 0,
        std::vector<vk::MeshChunk>{}));
    source.materials.push_back(0);
    source.staticInstanceBuffer = std::make_shared<vk::Buffer>(context, stride,
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::BufferLocation::HostVisible);
    scene::StaticReplayBatch batch{};
    batch.instanceCount = 1;
    batch.bounds = bounds;
    source.staticOpaqueBatches.push_back(batch);

    scene::SceneReplayObject rigid{};
    rigid.transform = math::mat4(1);
    rigid.sourceObjectIndex = 2;
    source.objects.push_back(rigid);
    auto resident = rigid;
    resident.sourceObjectIndex = 5;
    resident.staticBatched = true;
    resident.staticBatchCount = 1;
    source.objects.push_back(resident);
    auto ordinary = rigid;
    ordinary.sourceObjectIndex = 9;
    ordinary.instances = {instance(3), instance(4), instance(5)};
    source.objects.push_back(ordinary);
    auto skinned = rigid;
    skinned.sourceObjectIndex = 10;
    skinned.hasSkinning = true;
    skinned.instances = {instance(6), instance(7)};
    source.objects.push_back(skinned);
    auto chunkless = ordinary;
    chunkless.meshIndex = 1;
    chunkless.sourceObjectIndex = 11;
    source.objects.push_back(chunkless);
    auto last = rigid;
    last.sourceObjectIndex = std::numeric_limits<std::size_t>::max();
    source.objects.push_back(last);

    const auto range = [&](std::size_t first, std::size_t count,
                           std::size_t items, std::size_t bytes) {
        const auto cost = scene::estimateSceneSourceRangeCost(source, first, count);
        check(cost.queueItems == items && cost.dynamicInstanceBytes == bytes &&
              cost.queueItems == scene::countSceneSourceRangeItems(source, first, count),
              "source range replay cost mismatch");
    };
    const auto ordinaryCost = scene::estimateSceneSourceRangeCost(source, 9, 1);
    check(ordinaryCost.queueItems == 2 && ordinaryCost.dynamicInstanceBytes == 3 * stride,
          "scene replay instance byte cost mismatch");
    range(2, 1, 2, 0); // Identity draw uses no dynamic arena.
    range(5, 1, 1, 0); // The static batch uses external storage.
    range(9, 1, 2, 3 * stride); // Two chunks share three copied records.
    range(10, 1, 4, 2 * stride); // Skinning emits four items but copies two records.
    range(11, 1, 0, 0); // A chunkless mesh does not allocate, even with records.
    range(3, 2, 0, 0);
    range(5, 0, 0, 0);
    range(2, 10, 9, 5 * stride);
    range(13, std::numeric_limits<std::size_t>::max(), 2, 0);
    range(std::numeric_limits<std::size_t>::max(), 1, 2, 0);

    const auto cost = scene::estimateSceneReplayCost(source);
    check(cost.queueItems == 11 && cost.queueItems == scene::countSceneReplayItems(source) &&
          cost.dynamicInstanceBytes == 5 * stride, "scene replay instance byte cost mismatch");
    // The sentinel starts replay at an aligned nonzero offset. The arena has
    // exactly the predicted remaining bytes and still has spare item capacity.
    DrawQueue queue(context, 1, 6, &materials, nullptr, 24);
    const std::array sentinel{instance(1)};
    queue.drawInstanced(*source.meshes[0], 0, sentinel);
    const auto sentinelItem = queue.items()[0];
    const auto firstReplayItem = queue.items().size();
    scene::drawSceneHandle(queue, source);
    check(queue.items().size() - firstReplayItem == cost.queueItems &&
          std::memcmp(mapped(sentinelItem.instanceBuf) + sentinelItem.instanceOffset,
                      sentinel.data(), stride) == 0,
          "scene replay cost differs from real queue output");
    check(queue.items()[firstReplayItem + 3].instanceOffset == stride &&
          queue.items()[firstReplayItem + 5].instanceOffset == 4 * stride,
          "scene replay did not copy instance groups at predicted offsets");
    bool exhausted = false;
    try { queue.drawInstanced(*source.meshes[0], 0, sentinel); }
    catch (const DrawCapacityError& e) {
        exhausted = e.failure().stage == DrawCapacityStage::InstanceBytes &&
                    e.failure().requested == stride && e.failure().available == 0;
    }
    check(exhausted && queue.items().size() - firstReplayItem == cost.queueItems,
          "scene replay cost did not exactly fill instance arena");

    const auto invalidStaticRange = [&](std::size_t first, std::size_t count) {
        bool rejected = false;
        try { (void)scene::estimateSceneSourceRangeCost(source, first, count); }
        catch (const std::invalid_argument&) { rejected = true; }
        check(rejected, "source range replay cost accepted an invalid static selection");
    };
    source.staticOpaqueBatches[0].instanceCount = 0;
    invalidStaticRange(5, 1);
    check(scene::estimateSceneReplayCost(source).queueItems == cost.queueItems - 1,
          "whole replay cost did not skip invalid static batch");
    source.staticOpaqueBatches[0] = batch;
    auto buffer = std::move(source.staticInstanceBuffer);
    invalidStaticRange(5, 1);
    const auto noBuffer = scene::estimateSceneReplayCost(source);
    check(noBuffer.queueItems == cost.queueItems &&
          noBuffer.dynamicInstanceBytes == cost.dynamicInstanceBytes,
          "missing static buffer changed whole replay upper bound");
    source.staticInstanceBuffer = std::move(buffer);
    source.objects[2].meshIndex = static_cast<std::uint32_t>(source.meshes.size());
    bool invalidSelectedDynamic = false;
    try { (void)scene::estimateSceneSourceRangeCost(source, 9, 1); }
    catch (const std::runtime_error&) { invalidSelectedDynamic = true; }
    check(invalidSelectedDynamic, "source range replay cost accepted an invalid dynamic reference");
    bool invalidWhole = false;
    try { (void)scene::estimateSceneReplayCost(source); }
    catch (const std::runtime_error&) { invalidWhole = true; }
    check(invalidWhole, "whole replay cost accepted an invalid dynamic reference");
    source.objects[2] = ordinary;

    auto translucent = ordinary;
    translucent.sourceObjectIndex = 12;
    translucent.translucent = true;
    source.objects.insert(source.objects.end() - 1, translucent);
    range(12, 1, 2, 3 * stride);
    DrawQueue noTranslucency(context, 1, 8, &materials, nullptr, 24);
    check(scene::drawSceneSourceRange(noTranslucency, source, 12, 1) &&
          noTranslucency.items().empty(),
          "translucent replay cost did not remain an upper bound");
    scene::SceneHandle empty;
    const auto emptyCost = scene::estimateSceneSourceRangeCost(
        empty, 0, std::numeric_limits<std::size_t>::max());
    check(emptyCost.queueItems == 0 && emptyCost.dynamicInstanceBytes == 0,
          "empty scene replay cost differs");
}
}
int main() {
    try {
        failedReplay(DrawCapacityStage::SubmissionItems, 0);
        failedReplay(DrawCapacityStage::InstanceBytes, 1);
        successfulReplay();
        staticObjectPreflight();
        coldReplayBudget();
        sourceRangeReplay();
        replayCost();
        std::cout << "scene replay rollback passed\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
