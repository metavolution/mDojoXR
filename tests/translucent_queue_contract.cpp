// Behavioral admission for shared Basic visuals; no render or pixel claim.
#include "MeshPass.h"
#include "mgfx/FrameDrawIndex.h"
#include "mgfx/ViewOrchestrator.h"
#include "mgfx/scene/SceneDraw.h"
#include "mgfx/scene/DynamicInstance.h"
#include "mgfx/vk/Descriptor.h"
#include "render/DojoGameplayDraw.h"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
void expect(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
struct Layout {
    VkDevice device;
    VkDescriptorSetLayout handle;
    ~Layout() { vkDestroyDescriptorSetLayout(device, handle, nullptr); }
};

// Inspect the actual SceneDraw handoff before DrawQueue copies the payload to
// its private mapped arena; the queue and classifier are exercised separately.
struct SceneReplayCapture {
    unsigned plainTranslucent = 0;
    unsigned instancedTranslucent = 0;
    mgfx::math::mat4 group{1.0f};
    mgfx::math::vec4 tint{1.0f};
    std::vector<mgfx::vk::InstanceData> instances;

    template <typename... Args> void drawExternalInstancedBounded(Args&&...) {}
    template <typename... Args> void draw(Args&&...) {}
    template <typename... Args> void drawInstanced(Args&&...) {}
    template <typename... Args> void drawTranslucent(Args&&...) { ++plainTranslucent; }
    void drawTranslucentInstanced(
            const mgfx::vk::Mesh&, mgfx::MaterialHandle,
            std::span<const mgfx::vk::InstanceData> data,
            const mgfx::math::mat4& model, const mgfx::math::vec4& color,
            const mgfx::DrawOptions&) {
        ++instancedTranslucent;
        group = model;
        tint = color;
        instances.assign(data.begin(), data.end());
    }
};

void checkSingleTranslucentSceneReplay(mgfx::vk::Context& ctx, mgfx::MeshPass& pass) {
    using namespace mgfx;
    const std::array<vk::Vertex, 3> vertices{};
    const std::array<std::uint32_t, 3> indices{0, 1, 2};
    scene::SceneHandle handle;
    handle.meshes.push_back(std::make_unique<vk::Mesh>(
        ctx, vertices.data(), vertices.size(), indices.data(), indices.size()));
    handle.materials.push_back(kInvalidMaterial);

    scene::SceneObject source;
    source.transform[3] = {2, 3, -4, 1};
    source.baseColorTint = {.5f, .75f, .25f, .8f};
    source.instanceTints = {{2.0f, .25f, 1.0f, .5f}};
    source.instancePbrOverrides = {{.1f, .8f, 0.0f, 3.0f}};
    expect(scene::needsSingleDynamicInstance(source), "override fixture needs an instance");
    scene::SceneHandle::Object object{};
    object.meshIndex = object.materialIndex = 0;
    object.transform = source.transform;
    object.baseColorTint = source.baseColorTint;
    object.translucent = true;
    object.instances.push_back(scene::makeDynamicInstance(source));
    handle.objects.push_back(object);

    math::mat4 placement(1.0f);
    placement[3] = {-1, 0, 5, 1};
    const math::vec4 presentationTint{.5f, 1, 2, .5f};
    SceneReplayCapture capture;
    scene::detail::submitSceneHandle(capture, handle, placement, presentationTint);
    expect(capture.instancedTranslucent == 1 && capture.plainTranslucent == 0 &&
               capture.instances.size() == 1,
           "single translucent override did not reach instanced replay");
    const auto& instance = capture.instances[0];
    expect(capture.group == placement * source.transform &&
               instance.model == math::mat4(1.0f) &&
               capture.tint == source.baseColorTint * presentationTint &&
               instance.baseColorTint == source.instanceTints[0] &&
               instance.pbrOverride == source.instancePbrOverrides[0],
           "scene replay changed single-instance placement, tint or PBR");

    DrawQueue queue(ctx, 1, 4, nullptr, &pass, 4);
    scene::drawSceneHandle(queue, handle, placement, presentationTint);
    expect(queue.items().size() == 1 && queue.items()[0].translucent &&
               queue.items()[0].instanceCount == 1 &&
               queue.items()[0].instanceBuf != VK_NULL_HANDLE &&
               queue.items()[0].groupModel == capture.group &&
               queue.items()[0].baseColorTint == capture.tint,
           "translucent queue lost the scene instance or its group state");
    auto items = std::vector<DrawQueue::Item>(queue.items().begin(), queue.items().end());
    FrameDrawIndex index(4, 4);
    index.rebuild(items, 4);
    expect(index.translucentIndices().size() == 1 &&
               index.translucentIndices()[0] == 0 && index.genericCullingIndices().empty(),
           "single translucent scene instance entered an opaque/culling bucket");

    source.instanceTints.clear();
    source.instancePbrOverrides.clear();
    expect(!scene::needsSingleDynamicInstance(source), "plain fixture should use identity buffer");
    handle.objects[0].instances.clear();
    SceneReplayCapture plain;
    scene::detail::submitSceneHandle(plain, handle, placement, presentationTint);
    expect(plain.plainTranslucent == 1 && plain.instancedTranslucent == 0,
           "plain translucent object lost the identity-buffer path");
}
// Exercise the production Basic emitters all the way through the actual
// queue and frame classifier. This checks admission, not blended pixels.
void checkGameplayTranslucentQueue(mgfx::vk::Context& ctx, mgfx::MeshPass& pass) {
    using namespace mgfx;
    using namespace mdojo;
    const std::array<vk::Vertex, 3> vertices{};
    const std::array<std::uint32_t, 6> indices{0, 1, 2, 0, 1, 2};
    std::vector<vk::MeshChunk> chunks{{0, 3, {{0, 0, 0}, 1}},
                                       {3, 3, {{0, 0, 0}, 1}}};
    vk::Mesh blade(ctx, vertices.data(), vertices.size(), indices.data(), indices.size(),
                   false, std::move(chunks));
    DrawQueue queue(ctx, 1, 16, nullptr, &pass, 16);
    const SaberSegment saber{{0.0f, 1.0f, 0.0f}, {0.0f, 1.8f, 0.0f}};
    TrackingFrame tracking{};
    tracking.headsetTracked = 1;
    tracking.headsetPose.position[1] = 1.4f;
    tracking.headsetPose.position[2] = 2.0f;
    const auto saberState = liveSaberDrawState(saber, true, tracking.rightControllerPose);
    expect(saberState.visible, "test saber was not admitted");
    DojoSaberDrawResources resources{};
    resources.bladeMesh = &blade;
    resources.bladeMaterial = 11;
    resources.bladeAuraMaterial = 12;
    resources.saberGlowRibbonMesh = &blade;
    resources.saberGlowCapMesh = &blade;
    resources.saberGlowMaterial = 12;
    resources.bladeTrailMaterial = 13;
    resources.saberTrailEnabled = true;
    SaberTrail trail;
    const auto segment = [](float x) {
        return SaberSegment{{x, 1.0f, 0.0f}, {x, 1.8f, 0.0f}};
    };
    trail.observe(segment(0), true, 0);
    for (int i = 1; i <= 4; ++i) trail.observe(segment(i * 0.08f), true, 0.04f);

    queue.draw(blade, 10, math::mat4(1.0f)); // opaque control
    drawGameplaySaberBlade(queue, resources, saber, saberState.blade, tracking);
    drawGameplaySaberTrail(queue, resources, trail, SpatialCoachingIntent{});
    const auto& items = queue.items();
    expect(items.size() == 8, "opaque, aura, blade and trail must retain both mesh chunks");
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        const std::array<MaterialHandle, 4> materials{10, 12, 11, 13};
        const bool translucent = i / 2 == 1 || i / 2 == 3;
        expect(item.mesh == &blade && item.material == materials[i / 2] &&
                   item.translucent == translucent && item.firstIndex == (i % 2) * 3 &&
                   item.indexCount == 3 && item.instanceBuf != VK_NULL_HANDLE &&
                   item.instanceCount == (i / 2 == 3 ? 2u : 1u),
               "gameplay queue lost a material, chunk, instance or translucency");
        if (i >= 2) {
            expect((item.featureFlags & pbr::kFeatureFlagNoShadows) != 0,
                   "saber presentation lost no-shadow intent");
        }
    }
    expect(items[6].bounds.radius > 0.0f &&
               items[6].bounds.radius == items[7].bounds.radius &&
               glm::all(glm::equal(items[6].bounds.center, items[7].bounds.center)),
           "trail's supplied conservative bounds were not retained for both chunks");
    const auto glow = room01sSaberGlowProjection(
        saber.base, saber.tip, kSaberVisualCoreRadius, kSaberVisualAuraRadius * 2.5f,
        {0.0f, 1.4f, 2.0f}, resources.glowShape);
    const math::vec4 glowTint(0.06f, 0.50f, 2.4f, glow.ribbonOpacity);
    expect(glow.ribbonOpacity > 0.0f && glow.capOpacity == 0.0f,
           "fixture must select the side-on saber ribbon");
    for (std::size_t i = 2; i < items.size(); ++i) {
        const auto& expected = i < 4 ? glow.ribbonModel
                             : i < 6 ? saberState.blade : math::mat4(1.0f);
        for (int c = 0; c < 4; ++c)
            expect(glm::all(glm::equal(items[i].groupModel[c], expected[c])),
                   "gameplay transform changed during queue admission");
        const auto tint = i < 4 ? glowTint : math::vec4(1.0f);
        expect(glm::all(glm::equal(items[i].baseColorTint, tint)),
               "gameplay tint changed during queue admission");
    }
    auto classified = std::vector<DrawQueue::Item>(items.begin(), items.end());
    FrameDrawIndex index(16, 16);
    index.rebuild(classified, 16);
    const auto translucent = index.translucentIndices();
    expect(translucent.size() == 4 && translucent[0] == 2 && translucent[1] == 3 &&
               translucent[2] == 6 && translucent[3] == 7,
           "translucent gameplay items lost queue order or classification");
    for (auto i : translucent) {
        expect(classified[i].cullingIndex == DrawQueue::Item::kNoCullingIndex,
               "translucent item entered generic culling");
    }
    expect(index.genericCullingIndices().size() == 4,
           "opaque control/blade did not remain in generic classification");
    for (auto i : index.genericCullingIndices())
        expect(!classified[i].translucent, "translucent item entered opaque classification");
    for (const auto bucket : FrameDrawIndex::opaqueBucketOrder())
        for (const auto phase : {OpaqueDrawPhase::Early, OpaqueDrawPhase::Late})
            for (auto i : index.opaqueIndices(phase, bucket))
                expect(!classified[i].translucent, "translucent item entered an opaque bucket");
    for (const auto bucket : FrameDrawIndex::shadowBucketOrder())
        for (auto i : index.shadowIndices(bucket))
            expect(!classified[i].translucent, "translucent item entered a shadow bucket");
}

// Capture the emitter before queue admission so the queued transforms, tint,
// material and draw options can be compared across the real boundary.
struct TargetEmissionSink {
    struct Call {
        const mgfx::vk::Mesh* mesh;
        mgfx::MaterialHandle material;
        mgfx::math::mat4 model;
        mgfx::math::vec4 tint;
        mgfx::DrawOptions options;
        bool translucent;
    };
    std::vector<Call> calls;

    void draw(const mgfx::vk::Mesh& mesh, mgfx::MaterialHandle material,
              const mgfx::math::mat4& model, const mgfx::math::vec4& tint,
              const mgfx::DrawOptions& options) {
        calls.push_back({&mesh, material, model, tint, options, false});
    }
    void drawTranslucent(const mgfx::vk::Mesh& mesh, mgfx::MaterialHandle material,
                         const mgfx::math::mat4& model, const mgfx::math::vec4& tint,
                         const mgfx::DrawOptions& options) {
        calls.push_back({&mesh, material, model, tint, options, true});
    }
};

void checkTargetTranslucentQueue(mgfx::vk::Context& ctx, mgfx::MeshPass& pass,
                                 bool transparencyAvailable) {
    using namespace mgfx;
    using namespace mdojo;
    const std::array<vk::Vertex, 3> vertices{};
    const std::array<std::uint32_t, 6> indices{0, 1, 2, 0, 1, 2};
    std::vector<vk::MeshChunk> chunks{{0, 3, {{0, 0, 0}, 1}},
                                       {3, 3, {{0, 0, 0}, 1}}};
    vk::Mesh mesh(ctx, vertices.data(), vertices.size(), indices.data(), indices.size(),
                  false, std::move(chunks));
    DrawQueue queue(ctx, 1, 16, nullptr, &pass, 16);
    DojoTargetDrawResources resources{};
    resources.sphereMesh = &mesh;
    resources.targetGlowMesh = &mesh;
    resources.targetMaterial = 21;
    resources.targetHitMaterial = 22;
    resources.castDynamicShadows = false;
    const Target target{{0.0f, 1.4f, -2.0f}};
    const SaberSegment saber{{-0.3f, 1.4f, -2.0f}, {0.3f, 1.4f, -2.0f}};
    TrackingFrame tracking{};
    tracking.headsetTracked = 1;
    tracking.headsetPose.position[1] = 1.6f;
    const PracticeRoundModel round{};
    const BasicDrillModel drill{};
    const SpatialCoachingIntent coaching{};
    expect(targetSaberProximity01(target, saber, true) > 0.0f,
           "target queue fixture must exercise proximity fallback");

    for (const bool partial : {false, true}) {
        queue.resetPerFrame(0);
        resources.targetGlowMaterial = partial ? kInvalidMaterial : 23;
        TargetEmissionSink emitted;
        const auto emit = [&](auto& sink) {
            return drawGameplayTarget(sink, resources, &target, 0.0f, 0.0f,
                                      round, drill, false, saber, true, coaching,
                                      0.0f, &tracking);
        };
        expect(emit(emitted) && emit(queue), "target queue fixture must remain visible");
        expect(emitted.calls.size() == (partial ? 2u : 3u),
               "target emitter must produce the expected core, halo or glow calls");
        expect(emitted.calls[partial ? 1 : 0].material == resources.targetMaterial &&
                   !emitted.calls[partial ? 1 : 0].translucent,
               "target emitter must retain the opaque core");
        if (partial) {
            expect(emitted.calls[0].material == resources.targetHitMaterial &&
                       !emitted.calls[0].translucent,
                   "partial target resources must select the opaque halo");
        } else {
            for (std::size_t i : {1u, 2u})
                expect(emitted.calls[i].material == 23 && emitted.calls[i].translucent,
                       "complete target resources must emit both translucent glows");
        }

        const auto& items = queue.items();
        const std::size_t expectedCalls = partial ? 2u : (transparencyAvailable ? 3u : 1u);
        expect(items.size() == expectedCalls * 2,
               "target queue admission lost a draw or mesh chunk");
        std::size_t itemOffset = 0;
        for (const auto& call : emitted.calls) {
            if (call.translucent && !transparencyAvailable) continue;
            for (std::size_t chunk = 0; chunk < 2; ++chunk) {
                const auto& item = items[itemOffset++];
                expect(item.mesh == call.mesh && item.material == call.material &&
                           item.material != kInvalidMaterial && item.translucent == call.translucent &&
                           item.firstIndex == chunk * 3 && item.indexCount == 3 &&
                           item.instanceBuf != VK_NULL_HANDLE && item.instanceCount == 1 &&
                           (item.featureFlags & pbr::kFeatureFlagNoShadows) != 0 &&
                           !call.options.features.shadows &&
                           glm::all(glm::equal(item.baseColorTint, call.tint)),
                       "target queue lost draw identity, chunks, tint or no-shadow intent");
                for (int column = 0; column < 4; ++column)
                    expect(glm::all(glm::equal(item.groupModel[column], call.model[column])),
                           "target transform changed during queue admission");
            }
        }

        auto classified = std::vector<DrawQueue::Item>(items.begin(), items.end());
        FrameDrawIndex index(16, 16);
        index.rebuild(classified, 16);
        const auto translucent = index.translucentIndices();
        const std::size_t expectedTranslucent = !partial && transparencyAvailable ? 4u : 0u;
        expect(translucent.size() == expectedTranslucent,
               "target glow count changed in frame classification");
        for (std::size_t i = 0; i < translucent.size(); ++i) {
            expect(translucent[i] == i + 2 && classified[translucent[i]].translucent &&
                       classified[translucent[i]].cullingIndex == DrawQueue::Item::kNoCullingIndex,
                   "target translucent order or culling exclusion changed");
        }
        expect(index.genericCullingIndices().size() == (partial ? 4u : 2u),
               "target opaque work lost generic culling classification");
        for (auto i : index.genericCullingIndices())
            expect(!classified[i].translucent, "target glow entered generic culling");
        for (const auto bucket : FrameDrawIndex::opaqueBucketOrder())
            for (const auto phase : {OpaqueDrawPhase::Early, OpaqueDrawPhase::Late})
                for (auto i : index.opaqueIndices(phase, bucket))
                    expect(!classified[i].translucent, "target glow entered an opaque bucket");
        for (const auto bucket : FrameDrawIndex::shadowBucketOrder())
            for (auto i : index.shadowIndices(bucket))
                expect(!classified[i].translucent, "target glow entered a shadow bucket");
    }
}

void checkUnavailableTranslucentQueue(mgfx::vk::Context& ctx, mgfx::MeshPass& pass) {
    using namespace mgfx;
    using namespace mdojo;
    expect(!pass.translucentPipelinesAvailable(), "disabled fixture has translucent pipelines");
    const std::array<vk::Vertex, 3> vertices{};
    const std::array<std::uint32_t, 3> indices{0, 1, 2};
    vk::Mesh mesh(ctx, vertices.data(), vertices.size(), indices.data(), indices.size());
    DrawQueue queue(ctx, 1, 4, nullptr, &pass, 4);
    const std::array instances{vk::kIdentityInstance};
    queue.draw(mesh, 10, math::mat4(1.0f));
    queue.drawTranslucent(mesh, 11, math::mat4(1.0f));
    queue.drawTranslucentInstanced(mesh, 12, instances);
    DojoSaberDrawResources resources{};
    resources.bladeMesh = &mesh;
    resources.bladeTrailMaterial = 0;
    resources.saberTrailEnabled = true;
    SaberTrail trail;
    const auto segment = [](float x) {
        return SaberSegment{{x, 1.0f, 0.0f}, {x, 1.8f, 0.0f}};
    };
    trail.observe(segment(0), true, 0);
    for (int i = 1; i <= 4; ++i) trail.observe(segment(i * 0.08f), true, 0.04f);
    drawGameplaySaberTrail(queue, resources, trail, SpatialCoachingIntent{});
    expect(queue.drawTranslucentInstancedDirect(mesh, 13, 1).empty() &&
               queue.items().size() == 1 && !queue.items()[0].translucent &&
               queue.items()[0].material == 10,
           "unavailable translucent pipelines must leave existing opaque work intact");
}

// Exercise the same roster -> target -> queue path used by Basic. Unlike a
// single-target sink test, this catches a lost floor argument in the roster
// wrapper and verifies that both practice targets retain their own cue.
void checkTranslatedTargetRoster(mgfx::vk::Context& ctx, mgfx::MeshPass& pass,
                                 bool transparencyAvailable) {
    using namespace mgfx;
    using namespace mdojo;
    std::array<vk::Vertex, 3> vertices{};
    vertices[0].position = {-1.0f, 0.0f, 0.0f};
    vertices[1].position = {1.0f, 0.0f, 0.0f};
    vertices[2].position = {0.0f, 1.0f, 0.0f};
    const std::array<std::uint32_t, 3> indices{0, 1, 2};
    vk::Mesh mesh(ctx, vertices.data(), vertices.size(), indices.data(), indices.size());
    DrawQueue queue(ctx, 1, 8, nullptr, &pass, 8);
    DojoTargetDrawResources resources{};
    resources.sphereMesh = &mesh;
    resources.targetGlowMesh = &mesh;
    resources.targetMaterial = 21;
    resources.targetHitMaterial = 22;
    resources.targetGlowMaterial = 23;
    resources.castDynamicShadows = false;

    constexpr float translationY = 0.8f;
    const float floorY = kDojoDeckY + translationY;
    std::array targets{Target{{-1.0f, 1.4f + translationY, -2.0f}},
                       Target{{-0.5f, 1.4f + translationY, -2.0f}},
                       Target{{0.5f, 1.4f + translationY, -2.0f}}};
    targets[0].alive = false; // a hidden target must not consume a glow slot
    SessionReadView session{};
    session.practiceTargets = targets;
    TrackingFrame tracking{};
    tracking.headsetTracked = 1;
    tracking.headsetPose.position[1] = 1.6f + translationY;
    const SpatialCoachingIntent coaching{};
    const SaberTrail trail;

    for (const auto shape : {Room01sGlowShape::Reference, Room01sGlowShape::Compact}) {
        resources.glowShape = shape;
        for (const float selectedFloor : {floorY, std::numeric_limits<float>::quiet_NaN(),
                                          targets[1].position.y + 1.0f}) {
            queue.resetPerFrame(0);
            emitCombatTargetVisuals(queue, resources, session, coaching, trail,
                                    &tracking, selectedFloor);
            const bool groundingExpected = std::isfinite(selectedFloor) && selectedFloor == floorY;
            const std::size_t itemsPerTarget = transparencyAvailable
                ? (groundingExpected ? 3u : 2u) : 1u;
            const auto& items = queue.items();
            expect(items.size() == 2 * itemsPerTarget,
                   "translated roster must preserve target and eligible glow submissions");
            for (std::size_t targetIndex = 0; targetIndex < 2; ++targetIndex) {
                const auto& target = targets[targetIndex + 1];
                const std::size_t offset = targetIndex * itemsPerTarget;
                const auto& core = items[offset];
                expect(core.mesh == &mesh && core.material == resources.targetMaterial &&
                           !core.translucent &&
                           std::abs(core.groupModel[3].x - target.position.x) < 1e-5f &&
                           std::abs(core.groupModel[3].y - target.position.y) < 1e-5f,
                       "translated roster must retain each opaque target");
                if (transparencyAvailable) {
                    const auto& local = items[offset + 1];
                    expect(local.translucent && local.material == resources.targetGlowMaterial,
                           "translated roster lost a target's local glow");
                    if (groundingExpected) {
                        const auto& ground = items[offset + 2];
                        expect(ground.translucent && ground.material == resources.targetGlowMaterial &&
                                   std::abs(ground.groupModel[3].x - target.position.x) < 1e-5f &&
                                   std::abs(ground.groupModel[3].y - (floorY + 0.004f)) < 1e-5f &&
                                   std::abs(ground.groupModel[3].z - target.position.z) < 1e-5f,
                               "roster must forward the translated floor to each grounding disc");
                    }
                }
            }
            auto classified = std::vector<DrawQueue::Item>(items.begin(), items.end());
            FrameDrawIndex index(8, 8);
            index.rebuild(classified, 8);
            expect(index.translucentIndices().size() == items.size() - 2 &&
                       index.genericCullingIndices().size() == 2,
                   "target roster classification must retain opaque and translucent separation");
        }
    }
}

// The fade is authored by the target emitter. Check that the queue and frame
// index carry each target's distinct alpha without changing opaque hit cores.
void checkCutTargetFadeQueue(mgfx::vk::Context& ctx, mgfx::MeshPass& pass,
                             bool transparencyAvailable) {
    using namespace mgfx;
    using namespace mdojo;
    std::array<vk::Vertex, 3> vertices{};
    vertices[0].position = {-1.0f, 0.0f, 0.0f};
    vertices[1].position = {1.0f, 0.0f, 0.0f};
    vertices[2].position = {0.0f, 1.0f, 0.0f};
    const std::array<std::uint32_t, 3> indices{0, 1, 2};
    vk::Mesh mesh(ctx, vertices.data(), vertices.size(), indices.data(), indices.size());
    DrawQueue queue(ctx, 1, 8, nullptr, &pass, 8);
    DojoTargetDrawResources resources{};
    resources.sphereMesh = &mesh;
    resources.targetGlowMesh = &mesh;
    resources.targetMaterial = 21;
    resources.targetHitMaterial = 22;
    resources.targetGlowMaterial = 23;
    resources.castDynamicShadows = false;
    std::array targets{Target{{-0.3f, 1.4f, -2.0f}},
                       Target{{0.3f, 1.4f, -2.0f}}};
    targets[0].alive = targets[1].alive = false;
    targets[0].hitFlash01 = 1.0f;
    targets[1].hitFlash01 = 0.25f;
    SessionReadView session{};
    session.practiceTargets = targets;
    TrackingFrame tracking{};
    tracking.headsetTracked = 1;
    tracking.headsetPose.position[1] = 1.6f;
    const SpatialCoachingIntent coaching{};
    const SaberTrail trail;

    for (const auto shape : {Room01sGlowShape::Reference, Room01sGlowShape::Compact}) {
        resources.glowShape = shape;
        queue.resetPerFrame(0);
        TargetEmissionSink emitted;
        emitCombatTargetVisuals(emitted, resources, session, coaching, trail, &tracking);
        emitCombatTargetVisuals(queue, resources, session, coaching, trail, &tracking);
        expect(emitted.calls.size() == 6 &&
                   emitted.calls[4].tint.a < emitted.calls[1].tint.a &&
                   emitted.calls[5].tint.a < emitted.calls[2].tint.a,
               "cut targets must expose distinct fading local and floor glows");

        const auto& items = queue.items();
        expect(items.size() == (transparencyAvailable ? 6u : 2u),
               "cut target queue must retain both hit cores and eligible glows");
        std::size_t itemIndex = 0;
        for (const auto& call : emitted.calls) {
            if (call.translucent && !transparencyAvailable) continue;
            const auto& item = items[itemIndex++];
            expect(item.mesh == call.mesh && item.material == call.material &&
                       item.translucent == call.translucent &&
                       glm::all(glm::equal(item.baseColorTint, call.tint)) &&
                       (item.featureFlags & pbr::kFeatureFlagNoShadows) != 0,
                   "cut fade queue lost material, opacity or no-shadow policy");
            for (int column = 0; column < 4; ++column)
                expect(glm::all(glm::equal(item.groupModel[column], call.model[column])),
                       "cut fade queue changed target or glow placement");
        }

        auto classified = std::vector<DrawQueue::Item>(items.begin(), items.end());
        FrameDrawIndex index(8, 8);
        index.rebuild(classified, 8);
        const auto translucent = index.translucentIndices();
        expect(translucent.size() == (transparencyAvailable ? 4u : 0u) &&
                   index.genericCullingIndices().size() == 2,
               "cut fade classification must retain the opaque cores");
        if (transparencyAvailable) {
            const std::array<std::uint32_t, 4> expected{1, 2, 4, 5};
            for (std::size_t i = 0; i < expected.size(); ++i)
                expect(translucent[i] == expected[i] &&
                           classified[translucent[i]].baseColorTint.a ==
                               items[expected[i]].baseColorTint.a,
                       "frame classification changed cut glow order or alpha");
        }
    }
}

void checkMissingTranslucentPass(mgfx::vk::Context& ctx) {
    using namespace mgfx;
    const std::array<vk::Vertex, 3> vertices{};
    const std::array<std::uint32_t, 3> indices{0, 1, 2};
    vk::Mesh mesh(ctx, vertices.data(), vertices.size(), indices.data(), indices.size());
    // One slot holds the control; the other and the entire instance arena must
    // remain available after every rejected optional submission.
    DrawQueue queue(ctx, 1, 2, nullptr, nullptr, 2);
    const std::array instances{vk::kIdentityInstance, vk::kIdentityInstance};
    queue.draw(mesh, 10, math::mat4(1.0f));
    expect(queue.items().size() == 1, "missing-pass fixture needs one opaque control");
    const auto control = queue.items()[0];

    queue.drawTranslucent(mesh, 11, math::mat4(1.0f));
    expect(queue.items().size() == 1, "null pass admitted a translucent draw");
    queue.drawTranslucentInstanced(mesh, 12, instances);
    expect(queue.items().size() == 1, "null pass admitted an instanced translucent draw");
    expect(queue.drawTranslucentInstancedDirect(mesh, 13, instances.size()).empty() &&
               queue.items().size() == 1,
           "null pass admitted a direct translucent draw or writable span");
    expect(queue.items()[0].mesh == control.mesh &&
               queue.items()[0].material == control.material &&
               queue.items()[0].instanceBuf == control.instanceBuf &&
               queue.items()[0].instanceOffset == control.instanceOffset &&
               !queue.items()[0].translucent,
           "rejected translucent draws changed the existing opaque item");

    auto opaque = queue.drawInstancedDirect(mesh, 14, instances.size());
    expect(opaque.size() == instances.size() && queue.items().size() == 2 &&
               queue.items()[1].material == 14 && !queue.items()[1].translucent &&
               queue.items()[1].instanceOffset == 0 &&
               queue.items()[1].instanceCount == instances.size(),
           "rejected translucent draws consumed opaque item or instance capacity");
}
} // namespace

int main() {
    try {
        using namespace mgfx;
        vk::Context::CreateInfo ci;
        ci.appName = "TranslucentQueueContract";
        ci.nativeSurfaceMode = vk::NativeSurfaceMode::None;
        vk::Context ctx(ci);
        std::cout << "GPU: " << ctx.device().deviceName() << '\n';
        checkMissingTranslucentPass(ctx);
        ViewOrchestrator view(&ctx);
        view.initialize();
        auto builder = vk::DescriptorSetLayoutBuilder().addBinding(
            pbr::kMaterialScalarsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
        for (const auto& slot : pbr::kMaterialTextureSlots) {
            if (slot.state == pbr::MaterialTextureSlotState::Implemented)
                builder.addBinding(slot.binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
        }
        Layout material{ctx.device().logical(), builder.build(ctx.device().logical())};
        MeshPassConfig config{};
        config.hdrFormat = VK_FORMAT_R8G8B8A8_SRGB;
        config.depthFormat = VK_FORMAT_D32_SFLOAT;
        config.viewSetLayout = view.layout();
        config.materialSetLayout = material.handle;
        config.translucentEnabled = true;
        config.writeNormalGBufferConstraint = false;
        config.sampleCount = VK_SAMPLE_COUNT_1_BIT;
        config.directOutput = true;
        MeshPass enabled(&ctx, config);
        expect(enabled.translucentPipelinesAvailable(), "enabled fixture lacks translucent pipelines");
        checkSingleTranslucentSceneReplay(ctx, enabled);
        checkGameplayTranslucentQueue(ctx, enabled);
        checkTargetTranslucentQueue(ctx, enabled, true);
        checkTranslatedTargetRoster(ctx, enabled, true);
        checkCutTargetFadeQueue(ctx, enabled, true);
        config.translucentEnabled = false;
        MeshPass disabled(&ctx, config);
        checkUnavailableTranslucentQueue(ctx, disabled);
        checkTargetTranslucentQueue(ctx, disabled, false);
        checkTranslatedTargetRoster(ctx, disabled, false);
        checkCutTargetFadeQueue(ctx, disabled, false);
        std::cout << "translucent_queue_contract: OK\n";
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
