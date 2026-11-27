// Exercise the real DrawQueue translation unit without a Vulkan device.
#include "mgfx/DrawQueue.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Mesh.h"
#include "mgfx/FrameDrawIndex.h"
#include "mgfx/DigitalPanel.h"
#include "MeshPass.h"
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <vector>

namespace mgfx::vk {
Buffer::Buffer(Context& ctx, VkDeviceSize size, VkBufferUsageFlags usage, BufferLocation location, bool)
    : m_ctx(&ctx), m_buffer(reinterpret_cast<VkBuffer>(this)), m_size(size), m_usage(usage),
      m_location(location), m_mapped(::operator new(static_cast<std::size_t>(size))) {}
Buffer::~Buffer() { ::operator delete(m_mapped); }
Image::~Image() = default;
Pipeline::~Pipeline() = default;
Mesh::Mesh(Context&, Buffer* vbo, Buffer* ibo, std::size_t vertices, std::size_t indices,
           std::vector<MeshChunk> chunks)
    : m_vboRef(vbo), m_iboRef(ibo), m_vertexCount(static_cast<std::uint32_t>(vertices)),
      m_indexCount(static_cast<std::uint32_t>(indices)), m_chunks(std::move(chunks)) {
    if (!m_chunks.empty()) m_bounds = m_chunks.front().bounds;
}
Mesh::Mesh(Context&, std::shared_ptr<Buffer> vbo, std::shared_ptr<Buffer> ibo,
           std::uint32_t vertices, std::uint32_t indices,
           const math::BoundingSphere& bounds, MeshVertexFormat format)
    : m_vbo(std::move(vbo)), m_ibo(std::move(ibo)), m_vertexCount(vertices),
      m_indexCount(indices), m_bounds(bounds), m_chunks{{0, indices, bounds}}, m_vertexFormat(format) {}
}
namespace mgfx {
// The queue still calls its real interval and mesh eligibility checks. Only
// the native MeshPass capability is replaced, so this fixture needs no device.
std::uint32_t indirectCapacity = 4;
MeshPass::MeshPass(vk::Context* ctx, const MeshPassConfig& cfg) : m_ctx(ctx), m_cfg(cfg) {}
MeshPass::~MeshPass() = default;
void MeshPass::prepare() {}
void MeshPass::execute(const vk::FrameContext&) {}
void MeshPass::cleanup() {}
void MeshPass::validate(std::vector<std::string>&) const {}
std::uint32_t MeshPass::indirectDrawCountLimit() const noexcept { return indirectCapacity; }
VkDescriptorSet DigitalPanel::frameSet(std::uint32_t, std::uint64_t) const { return VK_NULL_HANDLE; }
unsigned drawMaterialLookups = 0;
MaterialLibrary::MaterialLibrary(vk::Context*, vk::DescriptorAllocator*, const MaterialLibraryConfig&) {
    m_materials.emplace_back();
    m_materials.back().refCount = 1;
}
MaterialLibrary::~MaterialLibrary() = default;
const MaterialEntry& MaterialLibrary::getForDraw(MaterialHandle h) {
    ++drawMaterialLookups;
    return m_materials.at(h);
}
const MaterialEntry& MaterialLibrary::get(MaterialHandle h) { return m_materials.at(h); }
}
namespace {
using namespace mgfx;
void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
bool near(float a, float b) { return std::abs(a - b) < 0.0001f; }
void noIdentity(const DrawQueue::Item& item) {
    check(!item.temporalObject.valid() && !item.temporalRigidCandidate, "non-rigid draw acquired identity");
}
const std::uint8_t* mapped(VkBuffer handle) {
    return static_cast<const std::uint8_t*>(reinterpret_cast<const vk::Buffer*>(handle)->mapped());
}

void instanceCollection() {
    vk::Context ctx;
    const math::BoundingSphere bounds{math::vec3(0), 1};
    vk::Mesh mesh(ctx, nullptr, nullptr, 6, 6, {{0, 3, bounds}, {3, 3, bounds}});
    vk::Mesh single(ctx, nullptr, nullptr, 3, 3, {{0, 3, bounds}});
    vk::Mesh emptyMesh(ctx, nullptr, nullptr, 0, 0, {});
    const math::mat4 group(1.0f);
    const math::vec4 tint(1.0f);
    constexpr auto fullStride = sizeof(vk::InstanceData);
    constexpr auto compactStride = sizeof(vk::CompactInstanceData);
    constexpr std::uint32_t unknownFlag = 1u << 5;
    const math::vec4 rawPayload(3, -4, 5, 6);
    std::array<vk::InstanceData, 2> full{};
    full[0].model[3].x = 2; full[1].model[3].x = 7;
    full[0].pbrOverride.z = std::bit_cast<float>(std::uint32_t{7});
    full[1].pbrOverride.z = std::bit_cast<float>(std::uint32_t{13});
    std::array<vk::CompactInstanceData, 3> compact{};
    for (std::size_t i = 0; i < compact.size(); ++i) {
        compact[i].posRadius = math::vec4(static_cast<float>(i * 3), 0, 0, 1);
        compact[i].baseColorTint.x = static_cast<float>(i + 1);
    }
    DrawOptions skin{}; skin.hasSkinning = true;
    const auto encoded = encodeDrawFeatures(skin.features, DrawVertexLayout::Full, true);

    for (bool raw : {false, true}) {
        const auto submitSkin = [&](DrawQueue& q) {
            if (raw) q.drawInstanced(mesh, 0, full, group, tint, pbr::RenderMode::Unlit,
                                      unknownFlag, true, true, rawPayload);
            else q.drawInstanced(mesh, 0, full, group, tint, skin);
        };
        DrawQueue q(ctx, 1, 4, nullptr, nullptr, 8);
        submitSkin(q);
        check(q.items().size() == 4, "skinned full draw did not publish C*K items");
        for (std::size_t i = 0; i < 4; ++i) {
            const auto& item = q.items()[i];
            check(item.firstIndex == 3 * (i / 2) && item.instanceCount == 1 &&
                  item.instanceOffset == (i % 2) * fullStride && item.hasSkinning &&
                  item.jointOffset == (i % 2 == 0 ? 7u : 13u) &&
                  item.firstInstance == 0 && !item.temporalInstances &&
                  item.worldBoundsValid == raw,
                  "skinned full item metadata, offset or bounds timing changed");
            noIdentity(item);
            check(item.featureFlags == (raw ? unknownFlag : encoded.flags) &&
                  item.extraData == (raw ? rawPayload : encoded.extraData),
                  "skinned full payload changed");
            check(item.bounds.center.x == (i % 2 == 0 ? 2.0f : 7.0f),
                  "skinned full instance bounds changed");
        }
        check(std::memcmp(mapped(q.items()[0].instanceBuf), full.data(), sizeof(full)) == 0,
              "skinned full upload bytes changed");

        DrawQueue itemBounded(ctx, 1, 4, nullptr, nullptr, 4);
        itemBounded.drawInstanced(single, 0, std::span(full).first(1));
        const auto seed = itemBounded.items()[0];
        auto* itemArena = const_cast<std::uint8_t*>(mapped(seed.instanceBuf));
        std::array<std::uint8_t, sizeof(full)> untouched{}; untouched.fill(0xa5);
        std::memcpy(itemArena + fullStride, untouched.data(), untouched.size());
        bool rejected = false;
        try { submitSkin(itemBounded); }
        catch (const DrawCapacityError& error) {
            const auto& failure = error.failure();
            rejected = failure.stage == DrawCapacityStage::SubmissionItems &&
                       failure.requested == 4 && failure.available == 3;
        }
        check(rejected && itemBounded.items().size() == 1 &&
              std::memcmp(mapped(seed.instanceBuf), full.data(), fullStride) == 0 &&
              std::memcmp(itemArena + fullStride, untouched.data(), untouched.size()) == 0,
              "skinned whole-call item refusal changed the queue");
        itemBounded.drawInstanced(single, 0, std::span(full).last(1));
        check(itemBounded.items().back().instanceOffset == fullStride &&
              std::memcmp(mapped(seed.instanceBuf) + fullStride, &full[1], fullStride) == 0,
              "skinned item refusal consumed instance bytes");

        DrawQueue byteBounded(ctx, 1, 2, nullptr, nullptr, 8);
        byteBounded.drawInstanced(single, 0, std::span(full).first(1));
        rejected = false;
        try { submitSkin(byteBounded); }
        catch (const DrawCapacityError& error) {
            const auto& failure = error.failure();
            rejected = failure.stage == DrawCapacityStage::InstanceBytes &&
                       failure.requested == 2 * fullStride && failure.available == fullStride;
        }
        check(rejected && byteBounded.items().size() == 1,
              "skinned byte refusal changed the queue");
        byteBounded.drawInstanced(single, 0, std::span(full).last(1));
        check(byteBounded.items().back().instanceOffset == fullStride &&
              std::memcmp(mapped(byteBounded.items()[0].instanceBuf), full.data(), sizeof(full)) == 0,
              "skinned byte refusal consumed or changed instance bytes");
    }

    DrawQueue mixed(ctx, 1, 5, nullptr, nullptr, 8);
    mixed.drawCompactInstanced(mesh, 0, std::span(compact).first(1), group, tint,
                               pbr::RenderMode::Unlit, unknownFlag | pbr::kFeatureFlagCompactKinetic,
                               true, false, rawPayload);
    mixed.drawInstanced(single, 0, std::span(full).first(1));
    mixed.drawCompactInstanced(mesh, 0, std::span(compact).subspan(1, 1));
    mixed.drawInstanced(single, 0, std::span(full).last(1), group, tint,
                        pbr::RenderMode::Unlit, unknownFlag, true, false, rawPayload);
    check(mixed.items().size() == 4, "mixed uploads lost items");
    const auto* bytes = mapped(mixed.items()[0].instanceBuf);
    const std::array<VkDeviceSize, 4> offsets{0, compactStride, compactStride + fullStride,
                                              2 * compactStride + fullStride};
    for (std::size_t i = 0; i < offsets.size(); ++i) {
        check(mixed.items()[i].instanceOffset == offsets[i] && offsets[i] % 16 == 0 &&
              mixed.items()[i].instanceBuf == mixed.items()[0].instanceBuf &&
              !mixed.items()[i].temporalInstances, "mixed upload offset or identity changed");
        noIdentity(mixed.items()[i]);
    }
    check(std::memcmp(bytes + offsets[0], &compact[0], compactStride) == 0 &&
          std::memcmp(bytes + offsets[1], &full[0], fullStride) == 0 &&
          std::memcmp(bytes + offsets[2], &compact[1], compactStride) == 0 &&
          std::memcmp(bytes + offsets[3], &full[1], fullStride) == 0,
          "mixed upload bytes changed");
    check(mixed.items()[0].isCompact && mixed.items()[0].indexCount == mesh.indexCount() &&
          !mixed.items()[0].cullingEligible && mixed.items()[0].worldBoundsValid &&
          mixed.items()[0].featureFlags == (unknownFlag | pbr::kFeatureFlagCompactKinetic) &&
          mixed.items()[0].extraData == rawPayload && mixed.items()[2].isCompact &&
          !mixed.items()[2].worldBoundsValid && mixed.items()[3].extraData == rawPayload &&
          mixed.items()[3].featureFlags == unknownFlag && mixed.items()[3].worldBoundsValid,
          "mixed upload payload, compact culling or bounds timing changed");

    DrawQueue kinetic(ctx, 1, 2, nullptr, nullptr, 4);
    DrawOptions kineticOptions{};
    kineticOptions.features.deformation = CompactKineticParams{};
    kinetic.drawCompactInstanced(mesh, 0, std::span(compact).first(1), group, tint, kineticOptions);
    for (const auto mask : {pbr::kFeatureFlagCompactKinetic, pbr::kFeatureFlagEpiSculptKinetic}) {
        kinetic.drawCompactInstanced(mesh, 0, std::span(compact).first(1), group, tint,
                                    pbr::RenderMode::Unlit, mask | unknownFlag, false, false, rawPayload);
    }
    check(kinetic.items().size() == 3 && !kinetic.items()[0].cullingEligible &&
          !kinetic.items()[1].cullingEligible && !kinetic.items()[2].cullingEligible &&
          kinetic.items()[1].featureFlags == (pbr::kFeatureFlagCompactKinetic | unknownFlag) &&
          kinetic.items()[2].featureFlags == (pbr::kFeatureFlagEpiSculptKinetic | unknownFlag),
          "compact kinetic draw entered culling or lost raw flags");

    for (bool raw : {false, true}) {
        const auto submitCompact = [&](DrawQueue& q, std::span<const vk::CompactInstanceData> input) {
            if (raw) q.drawCompactInstanced(mesh, 0, input, group, tint, pbr::RenderMode::Unlit,
                                             unknownFlag, false, false, rawPayload);
            else q.drawCompactInstanced(mesh, 0, input);
        };
        DrawQueue compactBytes(ctx, 1, 2, nullptr, nullptr, 8);
        compactBytes.drawCompactInstanced(mesh, 0, std::span(compact).first(1));
        bool rejected = false;
        try { submitCompact(compactBytes, compact); }
        catch (const DrawCapacityError& error) {
            const auto& failure = error.failure();
            rejected = failure.stage == DrawCapacityStage::InstanceBytes &&
                       failure.requested == 3 * compactStride && failure.available == 2 * fullStride - compactStride;
        }
        check(rejected && compactBytes.items().size() == 1, "compact exhaustion did not refuse the draw");
        compactBytes.drawCompactInstanced(mesh, 0, std::span(compact).subspan(1, 1));
        check(compactBytes.items().back().instanceOffset == compactStride &&
              std::memcmp(mapped(compactBytes.items()[0].instanceBuf) + compactStride,
                          &compact[1], compactStride) == 0,
              "compact byte refusal consumed instance bytes");

        DrawQueue compactItems(ctx, 1, 2, nullptr, nullptr, 1);
        compactItems.drawCompactInstanced(mesh, 0, std::span(compact).first(1));
        auto* writable = const_cast<std::uint8_t*>(mapped(compactItems.items()[0].instanceBuf));
        std::memset(writable + compactStride, 0xa5, compactStride);
        std::array<std::uint8_t, compactStride> sentinel{}; sentinel.fill(0xa5);
        rejected = false;
        try { submitCompact(compactItems, std::span(compact).subspan(1, 1)); }
        catch (const DrawCapacityError& error) {
            const auto& failure = error.failure();
            rejected = failure.stage == DrawCapacityStage::SubmissionItems &&
                       failure.requested == 1 && failure.available == 0;
        }
        check(rejected && compactItems.items().size() == 1 &&
              std::memcmp(writable, &compact[0], compactStride) == 0 &&
              std::memcmp(writable + compactStride, sentinel.data(), compactStride) == 0,
              "compact item refusal changed existing items or arena bytes");
    }

    DrawQueue empty(ctx, 1, 4, nullptr, nullptr, 8);
    empty.drawInstanced(mesh, 0, std::span(full).first(0));
    empty.drawInstanced(mesh, 0, std::span(full).first(0), group, tint, pbr::RenderMode::Unlit,
                        unknownFlag, false, false, rawPayload);
    empty.drawCompactInstanced(mesh, 0, std::span(compact).first(0));
    empty.drawCompactInstanced(mesh, 0, std::span(compact).first(0), group, tint,
                               pbr::RenderMode::Unlit, unknownFlag, false, false, rawPayload);
    empty.drawInstanced(emptyMesh, 0, std::span(full).first(1));
    check(empty.items().empty(), "empty submission published items");
    empty.drawInstanced(single, 0, std::span(full).first(1));
    check(empty.items().back().instanceOffset == 0, "empty or typed zero-chunk draw consumed bytes");
    empty.drawInstanced(emptyMesh, 0, std::span(full).first(1), group, tint,
                        pbr::RenderMode::Unlit, unknownFlag, false, false, rawPayload);
    check(empty.items().size() == 1, "raw zero-chunk draw published an item");
    empty.drawInstanced(single, 0, std::span(full).last(1));
    check(empty.items().back().instanceOffset == 2 * fullStride,
          "raw zero-chunk draw did not preserve upload consumption");
}
void mappedCollection() {
    vk::Context ctx;
    MaterialLibrary materials(&ctx, nullptr, {});
    auto& material = const_cast<MaterialEntry&>(materials.get(0));
    material.doubleSided = true;
    material.alphaTestedShadow = true;
    const math::BoundingSphere local{math::vec3(0), 1};
    const math::BoundingSphere supplied{math::vec3(1, 2, 3), 4};
    const math::BoundingSphere zero{math::vec3(0), 0};
    const math::BoundingSphere invalid{math::vec3(std::numeric_limits<float>::quiet_NaN(), 0, 0), 2};
    vk::Mesh mesh(ctx, nullptr, nullptr, 6, 6, {{0, 3, local}, {3, 3, local}});
    vk::Mesh single(ctx, nullptr, nullptr, 3, 3, {{0, 3, local}});
    vk::Mesh emptyMesh(ctx, nullptr, nullptr, 0, 0, {});
    const math::mat4 group(1.0f);
    const math::vec4 tint(0.2f, 0.3f, 0.4f, 0.5f), payload(3, -4, 5, 6);
    constexpr auto fs = sizeof(vk::InstanceData);
    constexpr auto cs = sizeof(vk::CompactInstanceData);
    constexpr std::uint32_t rawFlag = 1u << 5;
    DrawOptions options{};
    options.features.emissiveScale = 2.0f;
    const auto encoded = encodeDrawFeatures(options.features, DrawVertexLayout::Full, false);

    // Seed the arena, fill the remaining allocation, and verify each returned
    // span points into it without the engine writing or initializing its bytes.
    DrawQueue mixed(ctx, 1, 6, &materials, nullptr, 12);
    auto seed = mixed.drawInstancedDirect(single, 0, 1);
    auto* bytes = const_cast<std::uint8_t*>(mapped(mixed.items()[0].instanceBuf));
    std::memset(bytes, 0xa5, 6 * fs);
    seed[0].model = math::mat4(2.0f);
    auto raw = mixed.drawInstancedDirect(mesh, 0, 1, group, tint, pbr::RenderMode::Unlit,
                                         rawFlag, false, false, payload, supplied);
    auto compact = mixed.drawCompactInstancedDirect(mesh, 0, 1, group, tint, options, &supplied);
    auto typed = mixed.drawInstancedDirect(single, 0, 1, group, tint, options, &supplied);
    const std::array<std::size_t, 3> offsets{fs, 2 * fs, 2 * fs + cs};
    check(reinterpret_cast<std::uint8_t*>(raw.data()) == bytes + offsets[0] &&
          reinterpret_cast<std::uint8_t*>(compact.data()) == bytes + offsets[1] &&
          reinterpret_cast<std::uint8_t*>(typed.data()) == bytes + offsets[2],
          "mapped spans do not alias the expected arena slices");
    for (std::size_t i = fs; i < 3 * fs + cs; ++i)
        check(bytes[i] == 0xa5, "mapped submission initialized or copied arena bytes");
    for (auto offset : offsets) check(offset % 16 == 0, "mapped slice lost 16-byte alignment");
    raw[0].model = math::mat4(3.0f);
    compact[0].posRadius = math::vec4(4, 5, 6, 7);
    typed[0].model = math::mat4(4.0f);
    check(reinterpret_cast<const vk::InstanceData*>(bytes + offsets[0])->model == math::mat4(3.0f) &&
          reinterpret_cast<const vk::CompactInstanceData*>(bytes + offsets[1])->posRadius == math::vec4(4, 5, 6, 7) &&
          reinterpret_cast<const vk::InstanceData*>(bytes + offsets[2])->model == math::mat4(4.0f),
          "mapped writes did not land in the arena");
    check(mixed.items().size() == 5, "mapped full chunks or compact item count changed");
    material.doubleSided = material.alphaTestedShadow = false;
    for (std::size_t i = 1; i < mixed.items().size(); ++i) {
        const auto& item = mixed.items()[i];
        noIdentity(item);
        check(item.doubleSided && item.alphaTestedShadow && item.instanceCount == 1 &&
              item.instanceBuf == mixed.items()[0].instanceBuf,
              "mapped item lost frozen material or instance metadata");
    }
    check(mixed.items()[1].instanceOffset == offsets[0] && mixed.items()[2].instanceOffset == offsets[0] &&
          mixed.items()[1].firstIndex == 0 && mixed.items()[2].firstIndex == 3 &&
          mixed.items()[1].featureFlags == rawFlag && mixed.items()[1].extraData == payload &&
          mixed.items()[1].renderMode == pbr::RenderMode::Unlit && mixed.items()[1].worldBoundsValid &&
          mixed.items()[3].isCompact && mixed.items()[3].indexCount == mesh.indexCount() &&
          mixed.items()[3].instanceOffset == offsets[1] && !mixed.items()[3].worldBoundsValid &&
          mixed.items()[4].instanceOffset == offsets[2] && !mixed.items()[4].worldBoundsValid &&
          mixed.items()[4].featureFlags == encoded.flags && mixed.items()[4].extraData == encoded.extraData,
          "mapped metadata, payload, or bounds timing changed");
    math::AffineSphereTransform transform{};
    for (std::size_t i = 1; i < mixed.items().size(); ++i) {
        auto item = mixed.items()[i];
        DrawQueue::prepareItemWorldBounds(item, transform);
        check(item.worldBoundsValid && DrawQueue::usesGenericCulling(item) &&
              item.worldBounds.center == supplied.center && near(item.worldBounds.radius, supplied.radius),
              "supplied mapped bounds did not survive classification");
    }

    // Missing bounds are unknown; invalid and zero supplied bounds also fail
    // open when world bounds are prepared, for both full routes and compact.
    for (int route = 0; route < 3; ++route) {
        for (const auto* sphere : {static_cast<const math::BoundingSphere*>(nullptr), &zero, &invalid}) {
            DrawQueue q(ctx, 1, 2, nullptr, nullptr, 4);
            if (route == 0) q.drawInstancedDirect(single, 0, 1, group, tint, options, sphere);
            else if (route == 1) q.drawInstancedDirect(single, 0, 1, group, tint, pbr::RenderMode::Full,
                rawFlag, false, false, payload, sphere ? std::optional(*sphere) : std::nullopt);
            else q.drawCompactInstancedDirect(single, 0, 1, group, tint, options, sphere);
            auto item = q.items()[0];
            if (!sphere) check(!std::isfinite(item.bounds.radius) && !item.cullingEligible,
                               "missing mapped bounds were treated as known");
            check(item.worldBoundsValid == false, "invalid mapped world bounds were published valid");
            DrawQueue::prepareItemWorldBounds(item, transform);
            check(!item.worldBoundsValid && item.worldBounds.radius == 0 &&
                  !DrawQueue::usesGenericCulling(item), "invalid mapped bounds did not fail open");
        }
    }

    for (int route = 0; route < 3; ++route) {
        auto submit = [&](DrawQueue& q, const vk::Mesh& target, std::size_t count) {
            if (route == 0) (void)q.drawInstancedDirect(target, 0, count, group, tint, options);
            else if (route == 1) (void)q.drawInstancedDirect(target, 0, count, group, tint,
                pbr::RenderMode::Full, rawFlag, false, false, payload);
            else (void)q.drawCompactInstancedDirect(target, 0, count, group, tint, options);
        };
        const auto stride = route == 2 ? cs : fs;
        DrawQueue itemLimit(ctx, 1, 3, nullptr, nullptr, 2);
        auto first = itemLimit.drawInstancedDirect(single, 0, 1);
        auto* arena = const_cast<std::uint8_t*>(mapped(itemLimit.items()[0].instanceBuf));
        std::memset(arena, 0xa5, 3 * fs);
        first[0].model = math::mat4(5.0f);
        std::vector<std::uint8_t> before(arena, arena + 3 * fs);
        const auto priorItem = itemLimit.items()[0];
        bool refused = false;
        try { submit(itemLimit, mesh, 1); }
        catch (const DrawCapacityError& e) {
            refused = e.failure().stage == DrawCapacityStage::SubmissionItems &&
                      e.failure().requested == (route == 2 ? 1u : 2u);
        }
        // Compact emits one item, so fill the remaining slot before refusal.
        if (route == 2) {
            check(!refused && itemLimit.items().size() == 2, "compact mapped draw did not emit one item");
            before.assign(arena, arena + 3 * fs);
            refused = false;
            try { submit(itemLimit, single, 1); }
            catch (const DrawCapacityError& e) {
                refused = e.failure().stage == DrawCapacityStage::SubmissionItems &&
                          e.failure().requested == 1 && e.failure().available == 0;
            }
            check(refused && itemLimit.items().size() == 2 &&
                  std::memcmp(arena, before.data(), before.size()) == 0,
                  "compact item refusal changed existing items or arena");
        } else {
            check(refused && itemLimit.items().size() == 1 &&
                  itemLimit.items()[0].mesh == priorItem.mesh &&
                  itemLimit.items()[0].instanceOffset == priorItem.instanceOffset &&
                  itemLimit.items()[0].instanceCount == priorItem.instanceCount &&
                  std::memcmp(arena, before.data(), before.size()) == 0,
                  "mapped item refusal changed existing items or arena");
            submit(itemLimit, single, 1);
            check(itemLimit.items().back().instanceOffset == fs,
                  "mapped item refusal consumed arena space");
        }
        DrawQueue byteLimit(ctx, 1, 2, nullptr, nullptr, 8);
        auto firstByte = byteLimit.drawInstancedDirect(single, 0, 1);
        arena = const_cast<std::uint8_t*>(mapped(byteLimit.items()[0].instanceBuf));
        std::memset(arena, 0x6b, 2 * fs);
        firstByte[0].model = math::mat4(6.0f);
        before.assign(arena, arena + 2 * fs);
        refused = false;
        try { submit(byteLimit, single, 2 * fs / stride + 1); }
        catch (const DrawCapacityError& e) {
            refused = e.failure().stage == DrawCapacityStage::InstanceBytes && e.failure().available == fs;
        }
        check(refused && byteLimit.items().size() == 1 &&
              std::memcmp(arena, before.data(), before.size()) == 0,
              "mapped byte refusal changed existing items or arena");
        submit(byteLimit, single, 1);
        check(byteLimit.items().back().instanceOffset == fs,
              "mapped byte refusal consumed arena space");
        refused = false;
        try { submit(byteLimit, single, std::size_t{std::numeric_limits<std::uint32_t>::max()} + 1); }
        catch (const std::length_error&) { refused = true; }
        check(refused && byteLimit.items().size() == 2, "mapped count overflow was accepted");
    }

    for (bool rawRoute : {false, true}) {
        DrawQueue q(ctx, 1, 3, nullptr, nullptr, 4);
        DrawOptions skin{}; skin.hasSkinning = true;
        const auto full = [&](std::size_t count, bool shaderSkin, bool boolSkin, const vk::Mesh& target) {
            if (rawRoute) return q.drawInstancedDirect(target, 0, count, group, tint, pbr::RenderMode::Full,
                shaderSkin ? pbr::kFeatureFlagSkinning : rawFlag, false, boolSkin, payload);
            return q.drawInstancedDirect(target, 0, count, group, tint, boolSkin ? skin : options);
        };
        check(full(0, true, true, mesh).empty() && q.items().empty(), "zero mapped count was not a no-op");
        for (bool shaderSkin : {false, true}) {
            if (!rawRoute && shaderSkin) continue;
            bool refused = false;
            try { (void)full(1, shaderSkin, !shaderSkin, emptyMesh); }
            catch (const std::runtime_error&) { refused = true; }
            check(refused && q.items().empty(), "full mapped skin preflight accepted zero-chunk mesh");
        }
        auto unqueued = full(1, false, false, emptyMesh);
        check(unqueued.size() == 1 && q.items().empty(), "full zero-chunk mapped span was lost");
        auto following = full(1, false, false, single);
        check(q.items().size() == 1 && q.items()[0].instanceOffset == fs &&
              reinterpret_cast<std::uint8_t*>(following.data()) == mapped(q.items()[0].instanceBuf) + fs,
              "zero-chunk allocation or skin refusal consumed the wrong bytes");
    }
    DrawQueue compactZero(ctx, 1, 1, nullptr, nullptr, 1);
    check(compactZero.drawCompactInstancedDirect(mesh, 0, 0).empty() && compactZero.items().empty(),
          "zero compact mapped count was not a no-op");

    DrawOptions skin{}; skin.hasSkinning = true;
    DrawOptions kinetic{}; kinetic.features.deformation = CompactKineticParams{};
    DrawQueue cull(ctx, 1, 8, nullptr, nullptr, 12);
    cull.drawCompactInstancedDirect(mesh, 0, 1, group, tint, skin, &supplied);
    cull.drawCompactInstancedDirect(mesh, 0, 1, group, tint, kinetic, &supplied);
    std::array<vk::CompactInstanceData, 1> records{};
    records[0].posRadius = math::vec4(0, 0, 0, 1);
    cull.drawCompactInstanced(mesh, 0, records, group, tint, pbr::RenderMode::Full,
                              pbr::kFeatureFlagSkinning, false, false, payload);
    cull.draw(mesh, 0, group, tint, pbr::RenderMode::Full,
              pbr::kFeatureFlagSkinning, false, false, payload);
    cull.drawInstanced(mesh, 0, std::span<const vk::InstanceData>(seed.data(), 1), group, tint,
                       pbr::RenderMode::Full, pbr::kFeatureFlagSkinning, false, false, payload);
    check(cull.items()[0].hasSkinning && cull.items()[0].isCompact,
          "compact mapped skin palette support was lost");
    for (std::size_t i = 0; i < cull.items().size(); ++i) {
        auto item = cull.items()[i];
        DrawQueue::prepareItemWorldBounds(item, transform);
        check((i == 0 || !item.cullingEligible) && !DrawQueue::usesGenericCulling(item),
              "skin-bit or compact kinetic draw entered generic culling");
    }
}

void directCollection() {
    vk::Context ctx;
    MaterialLibrary materials(&ctx, nullptr, {});
    auto& material = const_cast<MaterialEntry&>(materials.get(0));
    material.doubleSided = true;
    material.alphaTestedShadow = true;
    material.usesSceneRefraction = true;
    material.publishedTextureFlags = pbr::kMaterialFlagSceneDepthWater;
    material.executionClass = MaterialExecutionClass::ExtendedPbr;
    material.hasTerrainLayerBindings = true;
    material.terrainLayersComplete = true;

    const math::BoundingSphere bounds0{math::vec3(1, 2, 3), 1};
    const math::BoundingSphere bounds1{math::vec3(-2, 1, 0), 2};
    vk::Mesh mesh(ctx, nullptr, nullptr, 6, 6, {{0, 3, bounds0}, {3, 3, bounds1}});
    math::mat4 model(1.0f);
    model[0][0] = model[1][1] = model[2][2] = 2.0f;
    model[3] = math::vec4(10, 20, 30, 1);
    const math::vec4 tint(0.2f, 0.3f, 0.4f, 0.5f);
    DrawOptions options{};
    options.features.windSway = true;
    options.features.shadows = false;
    options.features.emissiveScale = 2.0f;
    options.temporalObject = {71, 9};
    const auto encoded = encodeDrawFeatures(options.features, DrawVertexLayout::Full, false);
    DrawQueue q(ctx, 1, 4, &materials, nullptr, 12);
    drawMaterialLookups = 0;
    q.draw(mesh, 0, model, tint, options);
    check(drawMaterialLookups == 1 && q.items().size() == 2,
          "typed draw did not freeze material once for both chunks");
    q.draw(mesh, 0, model, tint, options.renderMode, encoded.flags, false, false,
           encoded.extraData, options.temporalObject);
    check(drawMaterialLookups == 2 && q.items().size() == 4,
          "raw draw did not freeze material once for both chunks");
    material.doubleSided = material.alphaTestedShadow = material.usesSceneRefraction = false;
    material.publishedTextureFlags = 0;
    material.executionClass = MaterialExecutionClass::CorePbr;
    material.hasTerrainLayerBindings = material.terrainLayersComplete = false;

    for (std::size_t i = 0; i < 2; ++i) {
        auto typed = q.items()[i];
        auto raw = q.items()[2 + i];
        const auto& local = i == 0 ? bounds0 : bounds1;
        for (const auto* item : {&typed, &raw}) {
            check(item->mesh == &mesh && item->material == 0 && item->groupModel == model &&
                  item->baseColorTint == tint && item->renderMode == options.renderMode &&
                  item->featureFlags == encoded.flags && item->extraData == encoded.extraData &&
                  item->firstIndex == 3 * i && item->indexCount == 3 && item->instanceCount == 1 &&
                  item->temporalObject == options.temporalObject && item->temporalRigidCandidate &&
                  !item->translucent, "direct chunk metadata differs");
            check(item->doubleSided && item->alphaTestedShadow && item->usesRefraction &&
                  item->usesSceneDepthWater && item->executionClass == MaterialExecutionClass::ExtendedPbr &&
                  item->hasTerrainLayerBindings && item->terrainLayersComplete,
                  "direct chunk lost its frozen material traits");
            check(item->bounds.center == local.center && item->bounds.radius > local.radius,
                  "direct chunk lost its wind-expanded local bounds");
        }
        check(!typed.worldBoundsValid && raw.worldBoundsValid,
              "direct world-bounds publication timing changed");
        const auto rawPublishedBounds = raw.worldBounds;
        math::AffineSphereTransform transform{};
        DrawQueue::prepareItemWorldBounds(typed, transform);
        DrawQueue::prepareItemWorldBounds(raw, transform);
        const math::vec3 expectedCenter = math::vec3(model * math::vec4(local.center, 1));
        check(typed.worldBoundsValid && raw.worldBoundsValid &&
              near(typed.worldBounds.center.x, expectedCenter.x) &&
              near(typed.worldBounds.center.y, expectedCenter.y) &&
              near(typed.worldBounds.center.z, expectedCenter.z) &&
              near(typed.worldBounds.radius, raw.worldBounds.radius) &&
              near(rawPublishedBounds.radius, raw.worldBounds.radius) &&
              typed.worldBounds.radius > 2 * local.radius &&
              DrawQueue::usesGenericCulling(typed) && DrawQueue::usesGenericCulling(raw),
              "direct world bounds or culling classification changed");
    }

    constexpr std::uint32_t unknownFlag = 1u << 5;
    const math::vec4 rawPayload(3, -4, 5, 6);
    q.draw(mesh, 0, model, tint, pbr::RenderMode::Unlit, unknownFlag,
           false, false, rawPayload, {});
    q.draw(mesh, 0, model, tint, DrawOptions{});
    check(q.items()[4].featureFlags == unknownFlag && q.items()[4].extraData == rawPayload &&
          q.items()[5].featureFlags == unknownFlag && q.items()[5].extraData == rawPayload &&
          !q.items()[4].temporalObject.valid() && q.items()[4].temporalRigidCandidate &&
          !q.items()[6].temporalObject.valid() && !q.items()[6].temporalRigidCandidate,
          "raw payload or direct identity distinction changed");

    DrawQueue bounded(ctx, 1, 2, &materials, nullptr, 3);
    bounded.draw(mesh, 0, model, tint, options);
    bool rejected = false;
    try {
        bounded.draw(mesh, 0, model, tint, pbr::RenderMode::Unlit, unknownFlag,
                     false, false, rawPayload, {});
    } catch (const DrawCapacityError& error) {
        const auto& failure = error.failure();
        rejected = failure.stage == DrawCapacityStage::SubmissionItems &&
                   failure.requested == 2 && failure.available == 1;
    }
    check(rejected && bounded.items().size() == 2 &&
          bounded.items()[0].temporalObject == options.temporalObject &&
          bounded.items()[1].temporalObject == options.temporalObject,
          "raw whole-call capacity refusal changed existing chunks");
    vk::Mesh single(ctx, nullptr, nullptr, 3, 3, {{0, 3, bounds0}});
    bounded.draw(single, 0, model, tint, pbr::RenderMode::Unlit, unknownFlag,
                 false, false, rawPayload, {});
    check(bounded.items().size() == 3 && bounded.items().back().mesh == &single,
          "raw whole-call refusal consumed the remaining item capacity");

    const auto lookupsBeforeSkip = drawMaterialLookups;
    bounded.drawTranslucent(mesh, 0, model, tint, options);
    bounded.drawTranslucent(mesh, 0, model, tint, pbr::RenderMode::Unlit, unknownFlag,
                            false, false, rawPayload, {});
    check(bounded.items().size() == 3 && drawMaterialLookups == lookupsBeforeSkip,
          "unavailable translucent pipeline changed queue or material state");
    auto travel = options;
    travel.features.pathTravel = PathTravelParams{};
    rejected = false;
    try { bounded.drawTranslucent(mesh, 0, model, tint, travel); }
    catch (const std::invalid_argument&) { rejected = true; }
    check(rejected && bounded.items().size() == 3 && drawMaterialLookups == lookupsBeforeSkip,
          "translucent path-travel rejection lost precedence over pipeline skip");
}

void windCollection() {
    vk::Context ctx;
    const math::BoundingSphere local{math::vec3(0, 2, 0), 1};
    vk::Mesh mesh(ctx, nullptr, nullptr, 3, 3, {{0, 3, local}});
    math::mat4 group(1.0f);
    group[0][0] = group[1][1] = group[2][2] = 0.1f;
    group[3] = math::vec4(5, 0, 0, 1);
    std::array<vk::InstanceData, 1> full{};
    full[0].model[0][0] = full[0].model[1][1] = full[0].model[2][2] = 0.1f;
    std::array<vk::CompactInstanceData, 1> compact{};
    const math::vec4 tint(1.0f);

    for (bool gusts : {false, true}) {
        const auto flags = pbr::kFeatureFlagWindSway |
            (gusts ? pbr::kFeatureFlagWindGust : 0u);
        DrawQueue queue(ctx, 1, 8, nullptr, nullptr, 8);
        queue.draw(mesh, 0, group, tint, pbr::RenderMode::Full, flags, false);
        queue.drawInstanced(mesh, 0, full, group, tint, pbr::RenderMode::Full, flags, false);
        for (float scale : {-0.25f, 0.0f, 0.1f}) {
            compact[0].posRadius = math::vec4(0, 0, 0, scale);
            queue.drawCompactInstanced(mesh, 0, compact, group, tint,
                                       pbr::RenderMode::Full, flags, false);
        }
        // All shaders use original local Y, even at zero/negative instance
        // scale, and add displacement after the shrinking group transform.
        const float minimumWindRadius = (gusts ? 0.335f : 0.12f) * 3.0f * 6.0f;
        for (std::size_t i = 0; i < queue.items().size(); ++i) {
            auto item = queue.items()[i];
            check(item.boundsContainWorldWind == (i != 0),
                  "copied wind bounds lost their world-metre allowance marker");
            check(item.worldBoundsValid && item.worldBounds.radius >= minimumWindRadius &&
                  DrawQueue::usesGenericCulling(item),
                  "wind/gust bound lost local pivot or shrank with placement");
            const auto immediate = item.worldBounds;
            math::AffineSphereTransform transform{};
            DrawQueue::prepareItemWorldBounds(item, transform);
            check(item.worldBoundsValid && immediate.center == item.worldBounds.center &&
                  immediate.radius == item.worldBounds.radius,
                  "immediate and classified wind bounds disagree");
        }
    }

    // Typed plain wind uses the same copied publishers and classification.
    DrawOptions options{};
    options.features.windSway = true;
    DrawQueue typed(ctx, 1, 4, nullptr, nullptr, 4);
    typed.draw(mesh, 0, group, tint, options);
    typed.drawInstanced(mesh, 0, full, group, tint, options);
    compact[0].posRadius = math::vec4(0);
    typed.drawCompactInstanced(mesh, 0, compact, group, tint, options);
    math::AffineSphereTransform transform{};
    for (const auto& published : typed.items()) {
        auto item = published;
        check(!item.worldBoundsValid, "typed wind bounds were prepared before classification");
        DrawQueue::prepareItemWorldBounds(item, transform);
        check(item.worldBoundsValid && item.worldBounds.radius >= 0.12f * 3.0f * 6.0f,
              "typed wind classification lost its world allowance");
    }

    // Unioning static spheres before adding their common wind allowance must
    // still cover every member, including collapsed compact geometry.
    const auto gustFlags = pbr::kFeatureFlagWindSway | pbr::kFeatureFlagWindGust;
    std::array<vk::InstanceData, 2> cloud{full[0], full[0]};
    cloud[1].model[3].x = 10.0f;
    std::array<vk::CompactInstanceData, 3> compactCloud{};
    compactCloud[0].posRadius = math::vec4(-6, 0, 0, -0.2f);
    compactCloud[1].posRadius = math::vec4(0, 0, 0, 0);
    compactCloud[2].posRadius = math::vec4(4, 0, 0, 0.1f);
    DrawQueue clouds(ctx, 1, 8, nullptr, nullptr, 2);
    clouds.drawInstanced(mesh, 0, cloud, group, tint, pbr::RenderMode::Full, gustFlags, false);
    clouds.drawCompactInstanced(mesh, 0, compactCloud, group, tint,
                               pbr::RenderMode::Full, gustFlags, false);
    const auto containsWindSphere = [](const math::BoundingSphere& outer,
                                       const math::vec3& center, float staticRadius) {
        return glm::length(center - outer.center) + staticRadius + 0.335f * 3.0f * 6.0f
               <= outer.radius + 0.0001f;
    };
    for (const auto& instance : cloud) {
        const auto center = math::vec3(group * instance.model * math::vec4(local.center, 1));
        check(containsWindSphere(clouds.items()[0].worldBounds, center, 0.01f),
              "full cloud union lost a member's wind allowance");
    }
    for (const auto& instance : compactCloud) {
        const auto center = math::vec3(group * math::vec4(
            math::vec3(instance.posRadius) + instance.posRadius.w * local.center, 1));
        check(containsWindSphere(clouds.items()[1].worldBounds, center,
                                0.1f * std::abs(instance.posRadius.w)),
              "compact cloud union lost a member's wind allowance");
    }

    // Supplied mapped bounds have already included the world-metre allowance.
    // The writable records are filled later; placement must preserve it now.
    const math::BoundingSphere supplied{math::vec3(0), 10.0f};
    DrawQueue mappedQueue(ctx, 1, 4, nullptr, nullptr, 4);
    auto fullSpan = mappedQueue.drawInstancedDirect(
        mesh, 0, 1, group, tint, pbr::RenderMode::Full,
        pbr::kFeatureFlagWindSway | pbr::kFeatureFlagWindGust,
        false, false, math::vec4(0), supplied);
    fullSpan[0] = full[0];
    auto compactSpan = mappedQueue.drawCompactInstancedDirect(
        mesh, 0, 1, group, tint, options, &supplied);
    compactSpan[0] = compact[0];
    for (const auto& published : mappedQueue.items()) {
        auto item = published;
        check(item.boundsContainWorldWind, "mapped supplied wind bounds lost their world marker");
        DrawQueue::prepareItemWorldBounds(item, transform);
        check(item.worldBoundsValid && item.worldBounds.radius >= supplied.radius,
              "mapped supplied wind allowance shrank with placement");
    }

    DrawQueue kinetic(ctx, 1, 4, nullptr, nullptr, 4);
    for (auto kineticFlag : {pbr::kFeatureFlagCompactKinetic, pbr::kFeatureFlagEpiSculptKinetic}) {
        kinetic.drawCompactInstanced(mesh, 0, compact, group, tint, pbr::RenderMode::Full,
            pbr::kFeatureFlagWindSway | pbr::kFeatureFlagWindGust | kineticFlag, false);
        check(!DrawQueue::usesGenericCulling(kinetic.items().back()),
              "wind bounds incorrectly certified compact kinetic deformation");
    }

    compact[0].posRadius.w = std::numeric_limits<float>::quiet_NaN();
    DrawQueue invalid(ctx, 1, 1, nullptr, nullptr, 1);
    invalid.drawCompactInstanced(mesh, 0, compact, group, tint, pbr::RenderMode::Full,
                                pbr::kFeatureFlagWindSway, false);
    check(!invalid.items()[0].worldBoundsValid && !DrawQueue::usesGenericCulling(invalid.items()[0]),
          "invalid compact wind bounds regained culling trust");

    // Bit 13 alone means path travel, not gusts; static bounds stay unchanged.
    DrawQueue travel(ctx, 1, 1, nullptr, nullptr, 1);
    travel.draw(mesh, 0, group, tint, pbr::RenderMode::Full,
                pbr::kFeatureFlagPathTravel, false);
    check(!travel.items()[0].boundsContainWorldWind &&
          near(travel.items()[0].worldBounds.radius, 0.1f),
          "path-travel alias incorrectly selected wind bounds");
}
void externalPublication() {
    vk::Context ctx;
    const math::BoundingSphere bounds{math::vec3(1, 2, 3), 2};
    vk::Buffer vbo(ctx, 256, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::BufferLocation::HostVisible);
    vk::Buffer ibo(ctx, 256, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, vk::BufferLocation::HostVisible);
    vk::Mesh mesh(ctx, &vbo, &ibo, 6, 6, {{0, 3, bounds}, {3, 3, bounds}});
    vk::Mesh single(ctx, &vbo, &ibo, 3, 3, {{0, 3, bounds}});
    vk::Mesh noBuffers(ctx, nullptr, nullptr, 3, 3, {{0, 3, bounds}});
    vk::Mesh noChunks(ctx, &vbo, &ibo, 3, 3, {});
    auto waterVbo = std::make_shared<vk::Buffer>(ctx, 256, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::BufferLocation::HostVisible);
    auto waterIbo = std::make_shared<vk::Buffer>(ctx, 256, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, vk::BufferLocation::HostVisible);
    vk::Mesh water(ctx, waterVbo, waterIbo, 3, 3, bounds, vk::MeshVertexFormat::Water);
    MaterialLibrary materials(&ctx, nullptr, {});
    MeshPass pass(&ctx, {});
    const auto buffer = reinterpret_cast<VkBuffer>(static_cast<std::uintptr_t>(0x100));
    const auto commands = reinterpret_cast<VkBuffer>(static_cast<std::uintptr_t>(0x200));
    const math::mat4 model(1.0f);
    const math::vec4 tint(0.2f, 0.3f, 0.4f, 0.5f), payload(3, 4, 5, 6);
    constexpr std::uint32_t rawFlags = 1u << 5;
    DrawOptions options{}; options.renderMode = pbr::RenderMode::Unlit;
    options.doubleSided = true; options.features.emissiveScale = 2.0f;
    options.temporalObject = {71, 9};
    std::array<vk::InstanceData, 1> instance{};
    instance[0].model[3].x = 2.0f;
    instance[0].baseColorTint = math::vec4(0.3f, 0.4f, 0.5f, 1.0f);

    for (bool compact : {false, true}) for (bool raw : {false, true}) {
        auto submit = [&](DrawQueue& q, VkBuffer b, std::uint32_t count) {
            if (compact && raw) q.drawExternalCompactInstanced(mesh, 0, b, 48, count, model, tint,
                pbr::RenderMode::Unlit, rawFlags, true, false, payload, kDrawViewMain | kDrawViewShadow);
            else if (compact) q.drawExternalCompactInstanced(mesh, 0, b, 48, count, model, tint, options);
            else if (raw) q.drawExternalInstanced(mesh, 0, b, 48, count, model, tint,
                pbr::RenderMode::Unlit, rawFlags, true, false, payload, kDrawViewMain | kDrawViewShadow);
            else q.drawExternalInstanced(mesh, 0, b, 48, count, model, tint, options);
        };
        DrawQueue q(ctx, 1, 2, &materials, &pass, 8);
        auto before = drawMaterialLookups;
        submit(q, VK_NULL_HANDLE, 3); submit(q, buffer, 0);
        check(q.items().empty() && drawMaterialLookups == before, "external empty call looked up material");
        submit(q, buffer, 3);
        check(q.items().size() == (raw ? 2u : 1u), "external topology changed");
        for (std::size_t i = 0; i < q.items().size(); ++i) {
            const auto& item = q.items()[i];
            check(item.mesh == &mesh && item.material == 0 && item.groupModel == model &&
                  item.baseColorTint == tint && item.instanceBuf == buffer && item.instanceOffset == 48 &&
                  item.instanceCount == 3 && item.firstInstance == 0 && item.isCompact == compact &&
                  item.firstIndex == (raw ? i * 3 : 0) && item.indexCount == (raw ? 3u : 6u) &&
                  item.externalInstanceStream && !item.isIndirect && item.doubleSided &&
                  item.renderMode == pbr::RenderMode::Unlit && item.viewMask == (raw ? (kDrawViewMain | kDrawViewShadow) : kDrawViewAll),
                  "external metadata or topology changed");
            if (raw) check(item.featureFlags == rawFlags && item.extraData == payload, "external raw payload changed");
            else check((item.featureFlags & pbr::kFeatureFlagEmissiveScale) && item.extraData.w == 2,
                       "external typed payload changed");
            check(!std::isfinite(item.bounds.radius) && !item.cullingEligible && !item.worldBoundsValid,
                  "external unknown bounds became trusted");
            noIdentity(item);
        }
        std::vector<DrawQueue::Item> classified(q.items().begin(), q.items().end());
        FrameDrawIndex index(8, 8);
        index.rebuild(classified, 8);
        check(index.genericCullingIndices().empty(), "external entered generic culling");
        for (const auto& item : classified)
            check(!item.worldBoundsValid && item.worldBounds.center == math::vec3(0) && item.worldBounds.radius == 0 &&
                  !DrawQueue::usesGenericCulling(item), "external classified bounds became trusted");

        DrawQueue known(ctx, 1, 2, &materials, &pass, 2);
        if (compact) {
            std::array<vk::CompactInstanceData, 1> compactInstance{};
            compactInstance[0].posRadius.w = 1;
            known.drawCompactInstanced(single, 0, compactInstance, model, tint, options);
        } else known.drawInstanced(single, 0, instance, model, tint, options);
        classified.push_back(known.items().front());
        index.rebuild(classified, 8);
        const std::array<math::vec4, pbr::kNumFrustumClipPlanes> planes{
            math::vec4(1, 0, 0, -100), math::vec4(-1, 0, 0, 200),
            math::vec4(0, 1, 0, 100), math::vec4(0, -1, 0, 100),
            math::vec4(0, 0, 1, 100), math::vec4(0, 0, -1, 100)};
        bool checkedOpaque = false, checkedShadow = false;
        for (auto bucket : FrameDrawIndex::opaqueBucketOrder()) {
            if (index.opaqueIndices(OpaqueDrawPhase::Early, bucket).size() < 2) continue;
            const auto& summary = index.opaqueBucketBounds(OpaqueDrawPhase::Early, bucket);
            check(!summary.allItemsCullable && summary.hasCullableItems &&
                  pbr::classifyBucketFrustum(summary, planes.data()) == pbr::FrustumCullResult::Intersecting,
                  "mixed external opaque bucket failed open");
            checkedOpaque = true;
        }
        for (auto bucket : FrameDrawIndex::shadowBucketOrder()) {
            if (index.shadowIndices(bucket).size() < 2) continue;
            const auto& summary = index.shadowBucketBounds(bucket);
            check(!summary.allItemsCullable && summary.hasCullableItems &&
                  pbr::classifyBucketFrustum(summary, planes.data()) == pbr::FrustumCullResult::Intersecting,
                  "mixed external shadow bucket failed open");
            checkedShadow = true;
        }
        check(checkedOpaque && checkedShadow, "mixed external items did not share buckets");
        q.drawInstanced(single, 0, instance);
        check(q.items().back().instanceOffset == 0, "external advanced instance arena");

        DrawQueue bounded(ctx, 1, 2, &materials, &pass, raw ? 2 : 1);
        bounded.drawInstanced(single, 0, instance);
        const auto seed = bounded.items().front();
        bool rejected = false;
        try { submit(bounded, buffer, 3); }
        catch (const DrawCapacityError& error) {
            rejected = error.failure().stage == DrawCapacityStage::SubmissionItems &&
                error.failure().requested == (raw ? 2u : 1u) && error.failure().available == (raw ? 1u : 0u);
        }
        check(rejected && bounded.items().size() == 1 && bounded.items()[0].mesh == seed.mesh &&
              bounded.items()[0].instanceBuf == seed.instanceBuf, "external capacity refusal was not atomic");
        std::vector<DrawQueue::Item> consumed;
        consumed.reserve(bounded.drawItemCapacity());
        bounded.takeItems(consumed);
        bounded.drawInstanced(single, 0, instance);
        check(bounded.items().back().instanceOffset == sizeof(vk::InstanceData) &&
              std::memcmp(mapped(seed.instanceBuf), instance.data(), sizeof(instance)) == 0,
              "external refusal advanced or changed instance arena");
    }

    for (bool raw : {false, true}) {
        auto submit = [&](DrawQueue& q, const vk::Mesh& m, VkBuffer cmd, VkDeviceSize offset,
                          std::uint32_t count, std::uint32_t stride, VkBuffer instances) {
            if (raw) q.drawExternalIndexedIndirect(m, 0, cmd, offset, count, stride, instances, 64,
                model, tint, pbr::RenderMode::Unlit, rawFlags, true, false, payload, true);
            else q.drawExternalIndexedIndirect(m, 0, cmd, offset, count, stride, instances, 64, model, tint, options);
        };
        DrawQueue q(ctx, 1, 2, &materials, &pass, 12);
        auto before = drawMaterialLookups;
        submit(q, mesh, VK_NULL_HANDLE, 0, 1, 20, buffer);
        submit(q, mesh, commands, 0, 0, 20, buffer);
        submit(q, mesh, commands, 0, 1, 20, VK_NULL_HANDLE);
        submit(q, noBuffers, commands, 0, 1, 20, buffer);
        submit(q, noChunks, commands, 0, 1, 20, buffer);
        submit(q, water, commands, 0, 1, 20, buffer);
        submit(q, mesh, commands, 2, 1, 20, buffer);
        submit(q, mesh, commands, 0, 2, 16, buffer);
        submit(q, mesh, commands, 0, 2, 22, buffer);
        submit(q, mesh, commands, 0, 5, 20, buffer);
        submit(q, mesh, commands, std::numeric_limits<VkDeviceSize>::max() - 19, 1, 20, buffer);
        if (!raw) {
            auto bad = options;
            bad.features.emissiveScale = std::numeric_limits<float>::quiet_NaN();
            q.drawExternalIndexedIndirect(mesh, 0, VK_NULL_HANDLE, 0, 1, 20, buffer, 64, model, tint, bad);
            check(drawMaterialLookups == before, "invalid indirect validated or looked up material");
            bool invalidOptions = false;
            try { q.drawExternalIndexedIndirect(mesh, 0, commands, 0, 1, 20, buffer, 64, model, tint, bad); }
            catch (const std::invalid_argument&) { invalidOptions = true; }
            check(invalidOptions && drawMaterialLookups == before, "eligible indirect skipped typed validation");
        }
        check(q.items().empty() && drawMaterialLookups == before, "invalid indirect call reached publication or material");
        submit(q, mesh, commands, 8, 2, 0, buffer); // zero stride canonicalizes to command size
        submit(q, mesh, commands, 12, 1, 1, buffer); // one command ignores stride
        submit(q, mesh, commands, std::numeric_limits<VkDeviceSize>::max() - 23, 1, 20, buffer);
        check(q.items().size() == 3, "valid indirect interval refused");
        for (std::size_t i = 0; i < q.items().size(); ++i) {
            const auto& item = q.items()[i];
            check(item.mesh == &mesh && item.material == 0 && item.groupModel == model && item.baseColorTint == tint &&
                  item.instanceBuf == buffer && item.instanceOffset == 64 && item.instanceCount == 0 &&
                  item.firstInstance == 0 && item.firstIndex == 0 && item.indexCount == 0 &&
                  item.indirectBuf == commands && item.indirectOffset == (i == 0 ? 8 : i == 1 ? 12 : std::numeric_limits<VkDeviceSize>::max() - 23) &&
                  item.indirectDrawCount == (i == 0 ? 2u : 1u) && item.indirectStride == (i == 0 ? 0u : i == 1 ? 1u : 20u) &&
                  item.isIndirect && !item.nonIndexedIndirect && item.externalInstanceStream && item.isCompact == raw &&
                  item.viewMask == kDrawViewAll && item.doubleSided && item.renderMode == pbr::RenderMode::Unlit,
                  "indirect metadata changed");
            if (raw) check(item.featureFlags == rawFlags && item.extraData == payload, "indirect raw payload changed");
            else check((item.featureFlags & pbr::kFeatureFlagEmissiveScale) && item.extraData.w == 2, "indirect typed payload changed");
            check(!std::isfinite(item.bounds.radius) && !item.cullingEligible && !item.worldBoundsValid,
                  "indirect unknown bounds became trusted");
            noIdentity(item);
        }
        std::vector<DrawQueue::Item> classified(q.items().begin(), q.items().end());
        FrameDrawIndex index(12, 12); index.rebuild(classified, 12);
        check(index.genericCullingIndices().empty(), "indirect entered generic culling");
        for (const auto& item : classified)
            check(!item.worldBoundsValid && item.worldBounds.center == math::vec3(0) && item.worldBounds.radius == 0,
                  "indirect classified bounds became trusted");
        q.drawInstanced(single, 0, instance);
        check(q.items().back().instanceOffset == 0, "indirect advanced instance arena");
        DrawQueue bounded(ctx, 1, 2, &materials, &pass, 1);
        bounded.drawInstanced(single, 0, instance);
        const auto seed = bounded.items().front();
        bool rejected = false;
        try { submit(bounded, mesh, commands, 0, 1, 20, buffer); }
        catch (const DrawCapacityError& e) {
            rejected = e.failure().stage == DrawCapacityStage::SubmissionItems &&
                       e.failure().requested == 1 && e.failure().available == 0;
        }
        check(rejected && bounded.items().size() == 1 && bounded.items()[0].mesh == seed.mesh &&
              bounded.items()[0].instanceBuf == seed.instanceBuf, "indirect capacity refusal was not atomic");
        std::vector<DrawQueue::Item> consumed;
        consumed.reserve(bounded.drawItemCapacity());
        bounded.takeItems(consumed);
        bounded.drawInstanced(single, 0, instance);
        check(bounded.items().back().instanceOffset == sizeof(vk::InstanceData) &&
              std::memcmp(mapped(seed.instanceBuf), instance.data(), sizeof(instance)) == 0,
              "indirect refusal advanced or changed instance arena");
    }
}
void run() {
    vk::Context ctx;
    const math::BoundingSphere bounds{math::vec3(0),1};
    vk::Mesh mesh(ctx,nullptr,nullptr,6,6,{{0,3,bounds},{3,3,bounds}});
    DrawQueue q(ctx,1,8,nullptr,nullptr,32);
    DrawOptions options{}; options.temporalObject={71,9}; options.doubleSided=true;
    options.features.shadows=false; options.features.emissiveScale=2.0f;
    const math::mat4 model(2.0f); const math::vec4 tint(0.2f,0.3f,0.4f,0.5f);
    q.draw(mesh,4,model,tint,options);
    check(q.items().size()==2,"direct draw did not retain both chunks");
    for (std::size_t i=0;i<2;++i) {
        const auto& item=q.items()[i];
        check(item.temporalObject==options.temporalObject && item.temporalRigidCandidate,
              "direct draw lost identity");
        check(item.mesh==&mesh && item.material==4 && item.groupModel==model && item.baseColorTint==tint &&
              item.firstIndex==3*i && item.indexCount==3 && item.instanceCount==1 && !item.translucent &&
              item.doubleSided && (item.featureFlags & pbr::kFeatureFlagNoShadows) &&
              (item.featureFlags & pbr::kFeatureFlagEmissiveScale) && item.extraData.w==2.0f,
              "direct draw metadata changed");
    }
    DrawOptions none{};
    q.draw(mesh,4,model,tint,none);
    noIdentity(q.items()[2]); noIdentity(q.items()[3]);
    auto skin=options; skin.hasSkinning=true;
    q.draw(mesh,4,model,tint,skin);
    check(q.items()[4].temporalObject==options.temporalObject && !q.items()[4].temporalRigidCandidate &&
          q.items()[5].temporalObject==options.temporalObject && !q.items()[5].temporalRigidCandidate,
          "skin admitted rigid candidate");
    auto relief=options; relief.features.deformation=ReliefDisplacementParams{0.1f,1.0f,false};
    q.draw(mesh,4,model,tint,relief);
    check(q.items()[6].temporalObject==options.temporalObject && !q.items()[6].temporalRigidCandidate &&
          q.items()[7].temporalObject==options.temporalObject && !q.items()[7].temporalRigidCandidate &&
          (q.items()[6].featureFlags & pbr::kFeatureFlagReliefDisplacement),"relief admitted rigid candidate");
    std::vector<vk::InstanceData> instances(2);
    q.drawInstanced(mesh,4,instances,model,tint,options);
    check(q.items().size()==10,"instanced draw lost chunks");
    noIdentity(q.items()[8]); noIdentity(q.items()[9]);
    q.drawExternalInstanced(mesh,4,reinterpret_cast<VkBuffer>(1),0,2,model,tint,options);
    check(q.items().size()==11 && q.items().back().externalInstanceStream,"external draw missing");
    noIdentity(q.items().back());
    q.drawTranslucent(mesh,4,model,tint,options);
    check(q.items().size()==11,"unavailable translucent pipelines queued items");
    instances[0].pbrOverride.z=std::bit_cast<float>(std::uint32_t{7});
    instances[1].pbrOverride.z=std::bit_cast<float>(std::uint32_t{13});
    q.drawInstanced(mesh,4,instances,model,tint,skin);
    check(q.items().size()==15,"skinned instances did not emit one item per chunk and instance");
    for (std::size_t i=0;i<4;++i) {
        const auto& item=q.items()[11+i];
        noIdentity(item);
        check(item.hasSkinning && item.instanceCount==1 && item.firstIndex==3*(i/2) &&
              item.jointOffset==(i%2==0?7u:13u),"skinned instance palette or chunk differs");
    }

    DrawQueue bounded(ctx,1,2,nullptr,nullptr,3);
    bounded.draw(mesh,4,model,tint,options);
    bool rejected=false;
    try { bounded.draw(mesh,4,model,tint,options); } catch (const std::exception&) { rejected=true; }
    check(rejected && bounded.items().size()==2 && bounded.items()[0].temporalObject==options.temporalObject,
          "capacity rejection changed queued items");
    auto badTint=tint; badTint.x=std::numeric_limits<float>::quiet_NaN(); rejected=false;
    try { bounded.draw(mesh,4,model,badTint,options); } catch (const std::invalid_argument&) { rejected=true; }
    check(rejected && bounded.items().size()==2 && bounded.items()[1].temporalObject==options.temporalObject,
          "invalid tint rejection changed queued items");
    DrawQueue skinBounded(ctx,1,2,nullptr,nullptr,3);
    rejected=false;
    try { skinBounded.drawInstanced(mesh,4,instances,model,tint,skin); }
    catch (const std::exception&) { rejected=true; }
    check(rejected && skinBounded.items().empty(),"skinned item product was partially admitted");
    skinBounded.drawInstanced(mesh,4,instances,model,tint,options);
    check(skinBounded.items().size()==2,"skinned rejection consumed instance arena");
    noIdentity(skinBounded.items()[0]); noIdentity(skinBounded.items()[1]);
}
}
int main() {
    try { run(); directCollection(); instanceCollection(); mappedCollection(); windCollection(); externalPublication(); std::cout << "typed rigid draw passed\n"; }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
