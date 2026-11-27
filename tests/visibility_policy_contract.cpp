// Pure classification contract: no GPU, window or room-specific selectors.
#include "mgfx/DrawFeatures.h"
#include "mgfx/FrameDrawIndex.h"
#include "mgfx/pbr/UnlitMaterialPush.h"
#include "mgfx/scene/SceneHandle.h"
#include "render/procedural2B/Room03BSceneCompaction.h"

#include <array>
#include <iostream>
#include <stdexcept>

namespace {
void expect(bool value, const char* why) {
    if (!value) throw std::runtime_error(why);
}
}

int main() try {
    using namespace mgfx;
    expect(encodeDrawVisibility(VisibilityPolicy::Normal) == 0, "default encoding changed");
    const auto flag = encodeDrawVisibility(VisibilityPolicy::AlwaysRender);
    expect(flag == pbr::kFeatureFlagAlwaysRender, "visibility ABI mismatch");
    bool rejected = false;
    try { (void)encodeDrawVisibility(static_cast<VisibilityPolicy>(255)); }
    catch (const std::invalid_argument&) { rejected = true; }
    expect(rejected, "invalid policy silently accepted");

    // Inline material RGBA occupies the ordinary feature word. Its alternate
    // visibility encoding must retain exact alpha/emission, even at zero gain.
    for (float strength : {0.0f, -0.0f, .5f, 16.0f}) for (bool marked : {false, true}) {
        pbr::MeshPushConstantBlock push{};
        push.featureFlags = marked ? flag : 0;
        pbr::PackedMaterialUBO material{};
        material.baseColorFactor = {.1f,.2f,.3f,.7f};
        material.emissive = {.4f,.5f,.6f,strength};
        pbr::packInlineUnlitMaterial(push, material);
        expect(std::bit_cast<float>(push.featureFlags) == .7f &&
               std::abs(push.extraData.w) == strength &&
               std::signbit(push.extraData.w) == marked,
               "inline material lost visibility, alpha or emission");
    }

    // A producer's positive eligibility cannot override the authored exception.
    // Exercise full, compact, external, skinned and translucent classification,
    // with eager/adaptive HZB and both direct-only and capacity-limited streams.
    for (auto capacity : {0u, 1u, 8u}) for (bool adaptive : {false, true}) {
        std::array<DrawQueue::Item, 7> items{};
        for (auto& item : items) {
            item.bounds = {{0, 0, -1000}, 1};
            item.material = 0;
            item.indexCount = 3;
            item.featureFlags = flag;
        }
        items[0].featureFlags = 0; // Normal control in the same opaque bucket.
        items[2].isCompact = true;
        items[3].externalInstanceStream = true;
        items[4].hasSkinning = true;
        items[5].translucent = items[6].translucent = true;
        items[6].featureFlags = 0;
        FrameDrawIndex index(8, 8);
        FrameDrawIndex::GenericHzbPolicy policy{.adaptive = adaptive};
        index.rebuild(items, capacity, std::nullopt, false, false, policy);
        expect(items[0].cullingEligible && items[6].cullingEligible,
               "normal items lost visibility optimization");
        for (unsigned i = 1; i < 6; ++i) {
            expect(!items[i].cullingEligible && !DrawQueue::usesGenericCulling(items[i]) &&
                   items[i].cullingIndex == DrawQueue::Item::kNoCullingIndex,
                   "marked item entered a CPU/GPU visibility path");
        }
        using B = FrameDrawIndex::OpaqueBucket;
        using P = OpaqueDrawPhase;
        expect(!index.opaqueBucketBounds(P::Early, B::CoreSingleFull).allItemsCullable,
               "mixed opaque bucket may reject its marked item");
        expect(!index.translucentBucketBounds().allItemsCullable,
               "mixed translucent bucket may reject its marked item");
        expect(index.cullingAdmission().candidateDraws == 1,
               "marked draws consumed generic culling capacity");
    }
    DrawQueue::Item item{};
    item.featureFlags = flag | pbr::kFeatureFlagNoShadows;
    for (auto execution : {MaterialExecutionClass::OpaqueUnlit,
                           MaterialExecutionClass::OpaqueUnlitTextured,
                           MaterialExecutionClass::OpaqueUnlitGuide}) {
        item.executionClass = execution;
        expect(DrawQueue::opaqueExecutionClass(item) == execution,
               "visibility forced a specialized material onto a slower shader");
    }
    expect(DrawQueue::analyticGuideDrawSupported(item), "guide rejected visibility intent");
    item.executionClass = MaterialExecutionClass::DigitalPanel;
    expect(DrawQueue::digitalPanelDrawSupported(item), "panel rejected visibility intent");
    item.executionClass = MaterialExecutionClass::TranslucentUnlit;
    item.translucent = true;
    expect(DrawQueue::translucentExecutionClass(item) == MaterialExecutionClass::TranslucentUnlit,
           "translucent unlit rejected visibility intent");

    // Static batch compaction must never merge Normal and AlwaysRender batches.
    {
        auto makeBatch = [](std::uint32_t first, std::uint32_t count, VisibilityPolicy vis) {
            scene::SceneHandle::StaticBatch b{};
            b.meshIndex = 0;
            b.materialIndex = 0;
            b.firstInstance = first;
            b.instanceCount = count;
            b.castShadows = true;
            b.windSway = false;
            b.visibility = vis;
            b.bounds = {{0.0f, 0.0f, 0.0f}, 1.0f};
            return b;
        };
        std::vector<scene::SceneHandle::StaticBatch> mixed{
            makeBatch(0, 2, VisibilityPolicy::Normal),
            makeBatch(2, 3, VisibilityPolicy::AlwaysRender),
            makeBatch(5, 4, VisibilityPolicy::AlwaysRender),
        };
        mdojo::procedural2B::compactRoom03BStaticBatchVector(mixed);
        expect(mixed.size() == 2 &&
               mixed[0].visibility == VisibilityPolicy::Normal && mixed[0].instanceCount == 2 &&
               mixed[1].visibility == VisibilityPolicy::AlwaysRender && mixed[1].instanceCount == 7,
               "static batch compaction merged mismatched visibility policies");
    }

    std::cout << "visibility_policy_contract: OK\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
}
