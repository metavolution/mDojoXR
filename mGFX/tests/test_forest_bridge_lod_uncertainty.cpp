// Actual bridge LOD methods and policy with a controlled CPU packing sink.
// Native buffers, GPU completion and the real packer are not exercised.
#include "ForestOpusBiome.h"
#include "ForestOpusEcology.h"
#include "ForestOpusFields.h"
#include "ForestOpusFlurry.h"
#include "ForestOpusGeometry.h"
#include "ForestOpusLod.h"
#include "ForestOpusPollinators.h"
#include "ForestOpusSelectionPackets.h"
#include "ForestOpusSlotRecords.h"
#include "mgfx/Drawable.h"
#include "mgfx/Engine.h"
#include "mgfx/FrameSlotBufferCache.h"
#include "mgfx/MaterialLibrary.h"
#include "mgfx/vk/Instance.h"
#include "mgfx/vk/Mesh.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#define private public
#include "ForestOpusRenderBridge.h"
#undef private

namespace mgfx {
FrameSlotBufferCache::FrameSlotBufferCache() = default;
FrameSlotBufferCache::~FrameSlotBufferCache() = default;
}
namespace epi_sculpt::forest_opus {
namespace {
#include "forest_lod_helpers.inc"
struct PackingSink {
    unsigned calls = 0;
    unsigned staticPublications = 0;
    unsigned bloomPublications = 0;
    std::uint64_t packetVisits = 0;
    bool fail = false;
};
PackingSink packing;
}
#include "forest_lod_methods.inc"

// A controlled stand-in for the expensive production packer. The actual LOD
// methods, selection projections, packet invalidations and dirty flags run.
void ForestOpusRenderBridge::assembleStatic() {
    ++packing.calls;
    staticPackingDirty_ = true;
    if (dynamicBloomStreamDirty_) {
        dynamicObservationValid_ = false;
        dynamicPrepared_ = false;
    }
    if (packing.fail) throw std::runtime_error("controlled packing failure");
    if (staticStreamDirty_) ++packing.staticPublications;
    if (dynamicBloomStreamDirty_) ++packing.bloomPublications;
    if (selectionPackets_.available()) {
        auto candidate = selectionPackets_.prepare([](std::uint32_t, std::span<std::uint32_t>,
                                                       SelectionPackets::Diagnostics&) {});
        packing.packetVisits = candidate.recordsVisited;
        selectionPackets_.commit(std::move(candidate));
    }
    staticPackingDirty_ = staticStreamDirty_ = dynamicBloomStreamDirty_ = false;
}
}
namespace {
using namespace epi_sculpt::forest_opus;
using Bridge = ForestOpusRenderBridge;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }

void prepare(Bridge& b) {
    packing = {};
    b.built_ = true;
    b.staticPackingDirty_ = b.staticStreamDirty_ = b.dynamicBloomStreamDirty_ = false;
    b.staticSlotReuseValid_ = true;
    b.slots_.resize(6);
    for (unsigned i : {2u, 3u, 4u}) b.slots_[i].dynamic = true;
    b.staticSlotDirty_.assign(6, 0);
    std::uint32_t seed = 0;
    while (hash01(seed ^ 0x10D5EEDu) < b.lod_.minKeep) ++seed;
    std::uint32_t survivorSeed = 0;
    while (hash01(survivorSeed ^ 0x10D5EEDu) >= b.lod_.minKeep) ++survivorSeed;
    for (unsigned i = 0; i < 102; ++i) {
        Bridge::Record r{};
        r.model = mgfx::math::mat4(1);
        r.plant.position = V3{i == 101 ? 10.0f : (i == 1 ? 4.0f : 0.0f), 0, 0};
        r.plant.seed = i == 1 ? survivorSeed : seed;
        r.plant.layer = Layer::Herb;
        r.nearSlot = 0; r.farSlot = 1; r.nearBloom = 2; r.reducedBloom = 3; r.farBloom = 4;
        r.appearance.showBloom = i != 2;
        if (i == 101) { r.nearSlot = 5; r.farSlot = Bridge::kDropWhenFar; }
        b.records_.push_back(r);
        b.lodRecordIndices_.push_back(i);
    }
    auto& herb = b.lodSpatialGroups_[0];
    herb.first = 0; herb.count = 101; herb.maxX = 4; herb.hasReducedBloom = true;
    auto& clutter = b.lodSpatialGroups_[1];
    clutter.first = 101; clutter.count = 1; clutter.minX = clutter.maxX = 10; clutter.dropWhenFar = true;
    clutter.hasReducedBloom = true;
    check(b.selectionPackets_.rebuild(b.records_.size(), b.slots_.size(),
          [&](std::size_t i) { return b.records_[i].plant.position; }), "packet fixture unavailable");
    auto initial = b.selectionPackets_.prepare([](std::uint32_t, std::span<std::uint32_t>,
                                                  SelectionPackets::Diagnostics&) {});
    b.selectionPackets_.commit(std::move(initial));
    check(b.updateView(V3{100, 0, 0}), "far fixture failed to classify");
    check(!b.records_[0].lodNear && !b.records_[0].lodKeep && !b.records_[0].fullSeedHeads &&
          !b.records_[101].lodKeep, "far fixture did not thin and drop records");
    check(!b.records_[1].lodNear && b.records_[1].lodKeep &&
          b.records_[1].lodScaleXZ > 1 && b.records_[1].lodScaleY > 1,
          "far fixture did not produce a scaled survivor");
    check(b.lodEyeValid_ && b.lodSpatialGroups_[0].selection.band != Bridge::LodGroupBand::Unknown,
          "far fixture did not establish reusable group proof");
    std::fill(b.staticSlotDirty_.begin(), b.staticSlotDirty_.end(), 0);
    b.dynamicPrepared_ = b.dynamicObservationValid_ = true;
    packing.packetVisits = 0;
}
void expectFine(const Bridge& b, const char* message) {
    for (const auto& r : b.records_) {
        check(r.lodNear && r.lodKeep && r.lodScaleXZ == 1 && r.lodScaleY == 1 && r.fullSeedHeads, message);
    }
    const auto hidden = b.selectRecord(b.records_[2]);
    check(hidden.stem == 0 && hidden.bloom == Bridge::kNoSlot && hidden.hiddenBloom,
          "fine fallback changed hidden seasonal bloom");
    check(!b.lodEyeValid_ && b.lodEyeCount_ == 0 &&
          b.lodSpatialGroups_[0].selection.band == Bridge::LodGroupBand::Unknown &&
          b.lodSpatialGroups_[1].selection.band == Bridge::LodGroupBand::Unknown, message);
}
void emptyFrame() {
    Bridge b; prepare(b);
    const unsigned staticBefore = packing.staticPublications, bloomBefore = packing.bloomPublications;
    mgfx::FrameViews views{};
    (void)b.updateViews(views);
    expectFine(b, "empty frame did not restore fine detail");
    check(packing.staticPublications > staticBefore && packing.bloomPublications > bloomBefore &&
          !b.dynamicPrepared_ && packing.packetVisits == b.records_.size() && b.staticSlotDirty_[0] && b.staticSlotDirty_[5],
          "empty frame did not invalidate and publish both selection streams");
    const unsigned packed = packing.calls;
    check(!b.updateViews(views) && packing.calls == packed,
          "repeated uncertain views unnecessarily repacked");
    const auto classifications = b.metrics_.lodRecordClassifications;
    (void)b.updateView(V3{100, 0, 0});
    check(b.metrics_.lodRecordClassifications > classifications && !b.records_[0].lodNear &&
          !b.records_[101].lodKeep, "finite recovery reused stale group or eye gate");
}
void emptySpan() {
    Bridge b; prepare(b);
    (void)b.updateViews(std::span<const V3>{});
    expectFine(b, "empty span did not restore fine detail");
}
void invalidEyes() {
    const std::array bad{std::numeric_limits<float>::quiet_NaN(),
                         std::numeric_limits<float>::infinity(),
                         -std::numeric_limits<float>::infinity()};
    for (float value : bad) for (int axis = 0; axis < 2; ++axis) for (int index = 0; index < 2; ++index) {
        Bridge b; prepare(b);
        std::array<V3, 2> eyes{V3{0, 0, 0}, V3{100, 0, 0}};
        if (axis == 0) eyes[index].x = value; else eyes[index].z = value;
        (void)b.updateViews(eyes);
        expectFine(b, "invalid eye did not restore fine detail");
        (void)b.updateView(V3{100, 0, 0});
        check(!b.records_[0].lodNear && !b.records_[101].lodKeep,
              "finite recovery after invalid eye remained stale");
    }
}
void oversizedSpan() {
    for (float fifth : {0.0f, std::numeric_limits<float>::quiet_NaN(), 100.0f}) {
        Bridge b; prepare(b);
        const std::array<V3, Bridge::kMaxLodEyes + 1> eyes{
            V3{100, 0, 0}, V3{100, 0, 0}, V3{100, 0, 0}, V3{100, 0, 0}, V3{fifth, 0, 0}};
        const auto prefix = std::span<const V3>(eyes.data(), Bridge::kMaxLodEyes);
        (void)b.updateViews(prefix);
        check(b.lodEyeValid_ && b.lodEyeCount_ == prefix.size() && !b.records_[0].lodNear &&
              !b.records_[101].lodKeep, "four far eyes did not establish a trusted prefix");
        const unsigned staticBefore = packing.staticPublications, bloomBefore = packing.bloomPublications;
        b.dynamicPrepared_ = b.dynamicObservationValid_ = true;
        (void)b.updateViews(eyes);
        expectFine(b, "oversized span did not restore fine detail");
        check(packing.staticPublications > staticBefore && packing.bloomPublications > bloomBefore &&
              !b.dynamicPrepared_ && packing.packetVisits == b.records_.size(),
              "oversized span did not publish both selection streams");
        const unsigned packed = packing.calls;
        check(!b.updateViews(eyes) && packing.calls == packed, "repeated oversized span repacked");
        const auto classifications = b.metrics_.lodRecordClassifications;
        (void)b.updateViews(prefix);
        check(b.metrics_.lodRecordClassifications > classifications && b.lodEyeValid_ &&
              b.lodEyeCount_ == prefix.size() && !b.records_[0].lodNear &&
              !b.records_[0].lodKeep && !b.records_[101].lodKeep,
              "valid prefix recovery reused stale proof or failed to thin and drop");
    }
}
void invalidFamily() {
    for (std::uint32_t count : {static_cast<std::uint32_t>(mgfx::kMaxPresentationViews + 1),
                                std::numeric_limits<std::uint32_t>::max()}) {
        Bridge b; prepare(b);
        mgfx::FrameViews views{};
        for (auto& view : views.views) view.eye = {100, 0, 0};
        views.count = static_cast<std::uint32_t>(views.views.size());
        (void)b.updateViews(views);
        check(b.lodEyeValid_ && b.lodEyeCount_ == views.views.size() && !b.records_[0].lodNear,
              "capacity family did not establish a trusted selection");
        const unsigned staticBefore = packing.staticPublications, bloomBefore = packing.bloomPublications;
        b.dynamicPrepared_ = b.dynamicObservationValid_ = true;
        views.count = count;
        (void)b.updateViews(views);
        expectFine(b, "invalid family did not restore fine detail");
        check(packing.staticPublications > staticBefore && packing.bloomPublications > bloomBefore &&
              !b.dynamicPrepared_ && packing.packetVisits == b.records_.size(),
              "invalid family did not publish both selection streams");
        const unsigned packed = packing.calls;
        check(!b.updateViews(views) && packing.calls == packed, "repeated invalid family repacked");
        const auto classifications = b.metrics_.lodRecordClassifications;
        views.count = static_cast<std::uint32_t>(views.views.size());
        (void)b.updateViews(views);
        check(b.metrics_.lodRecordClassifications > classifications && b.lodEyeValid_ &&
              b.lodEyeCount_ == views.views.size() && !b.records_[0].lodNear &&
              !b.records_[0].lodKeep && !b.records_[101].lodKeep,
              "capacity family recovery did not reclassify and remain trusted");
    }
}
void unsupportedViewsNoop() {
    const std::array<V3, Bridge::kMaxLodEyes + 1> eyes{};
    mgfx::FrameViews views{};
    views.count = std::numeric_limits<std::uint32_t>::max();
    for (bool disabled : {false, true}) {
        Bridge b; prepare(b);
        if (disabled) b.lod_.enabled = false; else b.built_ = false;
        const unsigned packed = packing.calls;
        const auto updates = b.metrics_.lodSelectionUpdates;
        check(!b.updateViews(eyes) && !b.updateViews(views) && packing.calls == packed &&
              b.metrics_.lodSelectionUpdates == updates && b.lodEyeValid_ &&
              !b.records_[0].lodNear && !b.records_[101].lodKeep,
              "unsupported views changed an unbuilt or disabled bridge");
    }
}
void stereoAndRetry() {
    Bridge b; prepare(b);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const auto beforeY = b.metrics_.lodSelectionUpdates;
    check(!b.updateView(V3{100, nan, 0}) && b.metrics_.lodSelectionUpdates == beforeY,
          "unused eye height affected horizontal rebin");
    const std::array<V3, 2> eyes{V3{100, nan, 0}, V3{0, nan, 0}};
    check(b.updateViews(eyes), "near stereo eye did not change detail");
    check(b.records_[0].lodNear && b.records_[0].lodKeep && b.records_[0].fullSeedHeads &&
          b.records_[101].lodNear && b.records_[101].lodKeep, "nearest stereo eye did not win");
    const auto updates = b.metrics_.lodSelectionUpdates;
    check(!b.updateViews(eyes) && b.metrics_.lodSelectionUpdates == updates,
          "unchanged finite eyes did not retain rebin gate");
    const std::array<V3, 2> swapped{eyes[1], eyes[0]};
    (void)b.updateViews(swapped);
    check(b.records_[0].lodNear && b.records_[0].lodKeep && b.records_[0].fullSeedHeads &&
          b.records_[101].lodNear && b.records_[101].lodKeep,
          "nearest stereo eye did not win with swapped order");
    (void)b.updateView(V3{100, 0, 0});
    b.dynamicPrepared_ = b.dynamicObservationValid_ = true;
    packing.fail = true;
    try { (void)b.updateViews(std::span<const V3>{}); throw std::runtime_error("packing failure was lost"); }
    catch (const std::runtime_error& e) {
        check(std::string_view(e.what()) == "controlled packing failure", "wrong packing exception");
    }
    check(b.staticPackingDirty_ && b.staticStreamDirty_ && b.dynamicBloomStreamDirty_ &&
          !b.dynamicPrepared_ && !b.dynamicObservationValid_,
          "failed packing lost dirty retry state");
    packing.fail = false;
    check(b.updateViews(std::span<const V3>{}) && !b.staticPackingDirty_ &&
          !b.staticStreamDirty_ && !b.dynamicBloomStreamDirty_ && packing.packetVisits == b.records_.size(),
          "pending uncertain selection did not retry packing");
    expectFine(b, "packing retry lost fine detail");
}
}
int main(int argc, char** argv) {
    try {
        if (argc > 1 && std::string_view(argv[1]) == "empty") emptyFrame();
        else if (argc > 1 && std::string_view(argv[1]) == "invalid") invalidEyes();
        else if (argc > 1 && std::string_view(argv[1]) == "oversized-span") oversizedSpan();
        else if (argc > 1 && std::string_view(argv[1]) == "invalid-family") invalidFamily();
        else { emptyFrame(); emptySpan(); invalidEyes(); oversizedSpan(); invalidFamily();
               unsupportedViewsNoop(); stereoAndRetry(); }
        std::cout << "forest bridge LOD uncertainty passed\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
