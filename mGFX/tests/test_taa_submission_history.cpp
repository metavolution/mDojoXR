// Extracted production methods exercise host state; fake Vulkan functions capture recording.
#include <vulkan/vulkan_core.h>
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/SceneTargetShape.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace {
unsigned checks = 0;
void check(bool condition, const char* message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
template<class Handle> Handle handle(std::uintptr_t value) {
    if constexpr (std::is_pointer_v<Handle>) return reinterpret_cast<Handle>(value);
    else return static_cast<Handle>(value);
}
struct CommandSink {
    std::uint32_t useHistory = 99;
    unsigned dispatches = 0;
    unsigned commands = 0;
    std::vector<VkImageMemoryBarrier2> barriers;
    VkImage copySource = VK_NULL_HANDLE, copyDestination = VK_NULL_HANDLE;
} sink;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline) { ++sink.commands; }
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint,
    VkPipelineLayout, std::uint32_t, std::uint32_t, const VkDescriptorSet*, std::uint32_t, const std::uint32_t*) { ++sink.commands; }
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout,
    VkShaderStageFlags, std::uint32_t, std::uint32_t size, const void* values) {
    check(size == sizeof(std::uint32_t), "unexpected push size");
    ++sink.commands;
    sink.useHistory = *static_cast<const std::uint32_t*>(values);
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdDispatch(VkCommandBuffer, std::uint32_t, std::uint32_t, std::uint32_t) {
    ++sink.dispatches;
    ++sink.commands;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo* info) {
    ++sink.commands;
    for (std::uint32_t i = 0; i < info->imageMemoryBarrierCount; ++i) sink.barriers.push_back(info->pImageMemoryBarriers[i]);
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdCopyImage(VkCommandBuffer, VkImage source, VkImageLayout,
    VkImage destination, VkImageLayout, std::uint32_t, const VkImageCopy*) {
    ++sink.commands;
    sink.copySource = source; sink.copyDestination = destination;
}

namespace mgfx {
namespace pbr {
void computeTAADispatchGroups(std::uint32_t width, std::uint32_t height,
                              std::uint32_t& x, std::uint32_t& y) {
    x = (width + 7) / 8; y = (height + 7) / 8;
}
}
struct Pipeline {
    VkPipeline handle() const { return ::handle<VkPipeline>(1); }
    VkPipelineLayout layout() const { return ::handle<VkPipelineLayout>(2); }
};
struct TAAPass {
#include "taa_structs.inc"
    SceneTargetShape m_targetShape{2, {{{16, 16}, {16, 16}}}};
    std::uint32_t m_framesInFlight = 3;
    bool m_temporalUncertain = false;
    std::unique_ptr<TargetGeneration> m_preparedTargets;
    std::unique_ptr<Pipeline> m_pipeline = std::make_unique<Pipeline>();
    VkExtent2D m_extent{16, 16};
    std::vector<Target> m_historyTargets, m_resolvedTargets;
    std::vector<VkDescriptorSet> m_descriptorSets;
    std::vector<DescriptorBindingState> m_boundDescriptors;
    std::vector<AcceptedHistoryState> m_acceptedHistory;
    std::vector<PendingHistoryFrame> m_pendingHistory;
    std::vector<bool> m_legacyPrepared;
    std::array<std::array<bool, 2>, PresentationResourceKey::kMaxViews> m_historyInitialized{};
    VkImageView boundHistory = VK_NULL_HANDLE;
    unsigned descriptorUpdates = 0, allocationCalls = 0;
    int failAllocation = -1;
    std::uintptr_t nextHandle = 1000;
    std::set<VkImage> allocated;
    TAAPass() : m_historyTargets(4), m_resolvedTargets(6), m_descriptorSets(6),
                m_boundDescriptors(6), m_acceptedHistory(2), m_pendingHistory(6), m_legacyPrepared(6) {
        for (std::size_t i = 0; i < m_historyTargets.size(); ++i) {
            m_historyTargets[i].image = ::handle<VkImage>(10 + i);
            m_historyTargets[i].view = ::handle<VkImageView>(20 + i);
        }
        for (std::size_t i = 0; i < m_resolvedTargets.size(); ++i) {
            m_resolvedTargets[i].image = ::handle<VkImage>(30 + i);
            m_resolvedTargets[i].view = ::handle<VkImageView>(40 + i);
        }
    }
    std::size_t key(std::uint32_t frame, std::uint32_t view) const {
        return PresentationResourceKey{frame, view}.index(m_framesInFlight);
    }
    std::size_t historyKey(std::uint32_t view, std::uint32_t ping) const { return view * 2u + ping; }
    void updateDescriptors(std::uint32_t, std::uint32_t, VkImageView, VkImageView,
                           VkImageView, VkImageView history) { boundHistory = history; ++descriptorUpdates; }
    void allocImage(Target& target, VkExtent2D extent, VkFormat, VkImageUsageFlags) {
        const auto id = nextHandle++;
        target.image = ::handle<VkImage>(id);
        allocated.insert(target.image);
        ++allocationCalls;
        if (static_cast<int>(allocationCalls) == failAllocation) throw std::runtime_error("injected allocation failure");
        target.memory = ::handle<VkDeviceMemory>(id);
        target.view = ::handle<VkImageView>(id);
        target.extent = extent;
    }
    void cleanTarget(Target& target) noexcept { allocated.erase(target.image); target = {}; }
    void destroyGeneration(TargetGeneration&) noexcept;
    void discardPreparedTargets() noexcept;
    void requireSettledTemporalWork() const;
    bool prepareTargetsIfNeeded(VkExtent2D, std::uint32_t);
    bool prepareTargetsIfNeeded(const SceneTargetShape&, std::uint32_t);
    void commitPreparedTargets() noexcept;
    void prepareView(std::uint32_t, std::uint32_t, VkImageView, VkImageView, VkImageView);
    PreparedView prepareView(std::uint32_t, std::uint32_t, std::uint64_t, std::uint64_t,
                             bool, bool, VkImageView, VkImageView, VkImageView);
    void recordDispatch(VkCommandBuffer, std::uint32_t, std::uint32_t);
    void stageBypass(std::uint32_t, std::uint32_t, std::uint64_t, std::uint64_t);
    bool isBypassed(std::uint32_t, std::uint32_t) const noexcept;
    void settleTemporalFrame(std::uint32_t, bool, bool) noexcept;
    VkImage resolvedImage(std::uint32_t frame, std::uint32_t view) const {
        return m_resolvedTargets[key(frame, view)].image;
    }
    VkImageView resolvedTarget(std::uint32_t frame, std::uint32_t view) const {
        return m_resolvedTargets[key(frame, view)].view;
    }
    const SceneTargetShape& targetShape() const noexcept { return m_targetShape; }
};
#include "taa_methods.inc"
struct FrameViewNames {
    std::string nameTAATarget = "taa", nameHDRTarget = "hdr";
};
struct HDRPass {
    struct Target { VkImage image = ::handle<VkImage>(101); VkImageView view = ::handle<VkImageView>(102); VkExtent2D extent{19, 11}; } target;
    const Target& hdrTarget(std::uint32_t, std::uint32_t) const { return target; }
};
struct PostProcessPipeline {
#include "taa_color_source_struct.inc"
    struct Ownership { bool taaPass = true; } m_ownership;
    HDRPass* m_hdrPass;
    TAAPass* m_taaPass;
    ColorSource resolveColorSource(std::uint32_t, std::uint32_t) const;
};
#include "taa_color_source_method.inc"
}
namespace {
using mgfx::TAAPass;
const auto hdr = handle<VkImageView>(101);
const auto velocity = handle<VkImageView>(102);
const auto depth = handle<VkImageView>(103);
TAAPass::PreparedView prepare(TAAPass& taa, unsigned slot, unsigned view, std::uint64_t sequence,
                              bool viewValid = true, bool contentValid = true,
                              VkImageView velocityView = velocity, std::uint64_t generation = 9) {
    return taa.prepareView(slot, view, sequence, generation, viewValid, contentValid,
                           hdr, velocityView, depth);
}
void record(TAAPass& taa, unsigned slot, unsigned view) {
    sink = {};
    taa.recordDispatch(VK_NULL_HANDLE, slot, view);
    check(sink.dispatches == 1 && sink.barriers.size() == 2, "recording commands incomplete");
    check(sink.barriers[0].oldLayout == VK_IMAGE_LAYOUT_GENERAL &&
          sink.barriers[0].newLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL &&
          sink.barriers[1].oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL &&
          sink.barriers[1].newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
          "recording exit transitions wrong");
}
bool sizeIs(VkExtent2D extent, unsigned width, unsigned height) {
    return extent.width == width && extent.height == height;
}
void targetGeneration() {
    TAAPass taa;
    mgfx::SceneTargetShape mono{1, {{{80, 45}, {0, 0}}}};
    mgfx::SceneTargetShape stereo{2, {{{32, 24}, {32, 24}}}};
    check(taa.prepareTargetsIfNeeded(mono, 3), "mono preparation did not allocate");
    check(taa.m_targetShape.viewCount == 2 && taa.m_historyTargets[0].image == handle<VkImage>(10),
          "candidate published before commit");
    auto& candidate = *taa.m_preparedTargets;
    std::set<VkImage> images;
    for (unsigned i = 0; i < candidate.historyTargets.size(); ++i) {
        const auto& t = candidate.historyTargets[i];
        check(sizeIs(t.extent, i / 2 == 0 ? 80 : 1, i / 2 == 0 ? 45 : 1),
              "mono history storage mapping");
        check(t.image && t.memory && t.view && images.insert(t.image).second, "history allocation not distinct and valid");
    }
    for (unsigned i = 0; i < candidate.resolvedTargets.size(); ++i) {
        const auto& t = candidate.resolvedTargets[i];
        check(sizeIs(t.extent, i % 2 == 0 ? 80 : 1, i % 2 == 0 ? 45 : 1),
              "mono resolve storage mapping");
        check(t.image && t.memory && t.view && images.insert(t.image).second, "resolve allocation not distinct and valid");
    }
    taa.commitPreparedTargets();
    check(taa.m_targetShape == mono && taa.allocated.size() == 10 && !taa.m_preparedTargets,
          "mono commit did not publish generation");
    const auto acceptedImage = taa.m_historyTargets[0].image;
    const auto acceptedResolve = taa.m_resolvedTargets[0].image;
    const auto allocations = taa.allocationCalls;
    check(!taa.prepareTargetsIfNeeded(mono, 3) && taa.allocationCalls == allocations,
          "same-shape refresh allocated");
    prepare(taa, 0, 0, 1); record(taa, 0, 0); taa.settleTemporalFrame(0, true, true);
    taa.m_boundDescriptors[0].hdrView = hdr;
    check(taa.m_acceptedHistory[0].valid && taa.m_historyInitialized[0][0], "history setup failed");
    auto acceptedUnchanged = [&] {
        return taa.m_targetShape == mono && taa.m_historyTargets[0].image == acceptedImage &&
               taa.m_resolvedTargets[0].image == acceptedResolve && taa.allocated.size() == 10 &&
               taa.m_acceptedHistory[0].valid && taa.m_historyInitialized[0][0] &&
               taa.m_boundDescriptors[0].hdrView == hdr;
    };
    check(taa.prepareTargetsIfNeeded(stereo, 3) && taa.m_targetShape == mono,
          "stereo candidate published shape");
    taa.discardPreparedTargets();
    check(acceptedUnchanged(), "discard damaged accepted generation");
    for (unsigned offset : {2u, 6u}) {
        taa.failAllocation = static_cast<int>(taa.allocationCalls + offset);
        bool failed = false;
        try { taa.prepareTargetsIfNeeded(stereo, 3); } catch (const std::runtime_error&) { failed = true; }
        check(failed && !taa.m_preparedTargets && acceptedUnchanged(), "partial allocation damaged accepted generation");
    }
    taa.failAllocation = -1;
    for (unsigned capacity : {0u, 4u}) {
        const auto before = taa.allocationCalls;
        bool failed = false;
        try { taa.prepareTargetsIfNeeded(stereo, capacity); } catch (const std::exception&) { failed = true; }
        check(failed && taa.allocationCalls == before && acceptedUnchanged(), "invalid capacity allocated or changed accepted state");
    }
    const auto updates = taa.descriptorUpdates;
    bool rejected = false;
    try { prepare(taa, 0, 1, 2); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected && taa.descriptorUpdates == updates, "dormant temporal preparation updated descriptors");
    rejected = false;
    try { taa.prepareView(0, 1, hdr, velocity, depth); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected && taa.descriptorUpdates == updates, "dormant cold preparation updated descriptors");
    sink = {};
    rejected = false;
    try { taa.recordDispatch(VK_NULL_HANDLE, 0, 1); } catch (const std::logic_error&) { rejected = true; }
    check(rejected && sink.commands == 0, "dormant recording issued commands");
    mgfx::HDRPass hdrOwner;
    mgfx::PostProcessPipeline post{{}, &hdrOwner, &taa};
    auto selected = post.resolveColorSource(0, 0);
    check(selected.image == acceptedResolve && sizeIs(selected.extent, 80, 45), "TAA source extent incorrect");
    taa.stageBypass(0, 0, 2, 9);
    selected = post.resolveColorSource(0, 0);
    check(selected.image == hdrOwner.target.image && sizeIs(selected.extent, 19, 11), "HDR bypass extent incorrect");
    taa.settleTemporalFrame(0, false, false);
    check(taa.prepareTargetsIfNeeded(stereo, 3), "stereo preparation failed");
    for (const auto& t : taa.m_preparedTargets->historyTargets) check(sizeIs(t.extent, 32, 24), "stereo history extent incorrect");
    for (const auto& t : taa.m_preparedTargets->resolvedTargets) check(sizeIs(t.extent, 32, 24), "stereo resolve extent incorrect");
    taa.commitPreparedTargets();
    check(taa.m_targetShape == stereo && taa.m_historyTargets[0].image != acceptedImage &&
          taa.allocated.size() == 10 && !taa.m_acceptedHistory[0].valid &&
          !taa.m_historyInitialized[0][0] && taa.m_boundDescriptors[0].hdrView == VK_NULL_HANDLE,
          "commit failed to publish and invalidate generation state");
}
void slotsAndRetry() {
    TAAPass taa;
    auto first = prepare(taa, 2, 0, 1);
    check(!first.useHistory && first.priorHistory == VK_NULL_HANDLE && !first.currentInitialized &&
          first.currentHistory == handle<VkImage>(10) && taa.boundHistory == hdr, "first frame not cold");
    record(taa, 2, 0);
    check(sink.useHistory == 0 && sink.copyDestination == first.currentHistory &&
          !taa.m_historyInitialized[0][0] && !taa.m_acceptedHistory[0].valid, "recording primed history");
    taa.settleTemporalFrame(2, true, true);
    check(taa.m_historyInitialized[0][0] && !taa.m_historyInitialized[0][1] &&
          taa.m_acceptedHistory[0].renderSequence == 1, "cold acceptance failed");
    auto second = prepare(taa, 0, 0, 2);
    check(second.useHistory && second.priorHistory == first.currentHistory &&
          second.currentHistory == handle<VkImage>(11) && !second.currentInitialized &&
          taa.boundHistory == handle<VkImageView>(20), "slot-independent predecessor incorrect");
    record(taa, 0, 0);
    check(sink.useHistory == 1 && sink.copyDestination == second.currentHistory, "warm resolve commands wrong");
    taa.settleTemporalFrame(0, false, false);
    check(taa.m_acceptedHistory[0].renderSequence == 1 && !taa.m_historyInitialized[0][1], "rejection advanced history");
    auto retry = prepare(taa, 1, 0, 2);
    check(retry.useHistory && retry.priorHistory == first.currentHistory, "rejected work could not retry");
    taa.settleTemporalFrame(1, true, true);
    check(taa.m_acceptedHistory[0].renderSequence == 1 && !taa.m_historyInitialized[0][1], "unrecorded acceptance primed");
    retry = prepare(taa, 0, 0, 2); record(taa, 0, 0); taa.settleTemporalFrame(0, true, true);
    auto third = prepare(taa, 1, 0, 3);
    check(third.useHistory && third.priorHistory == retry.currentHistory &&
          third.currentHistory == first.currentHistory && third.currentInitialized,
          "third sequence did not reuse correct history image");
    taa.settleTemporalFrame(1, false, false);
}
void invalidAndBypass() {
    TAAPass taa;
    mgfx::HDRPass hdrOwner;
    mgfx::PostProcessPipeline post{{}, &hdrOwner, &taa};
    const mgfx::FrameViewNames names{};
    auto start = prepare(taa, 0, 0, 1, false);
    check(!start.useHistory && post.resolveColorSource(0, 0).resourceName(names) == "taa",
          "cold admissible view did not select the TAA output");
    record(taa, 0, 0); taa.settleTemporalFrame(0, true, true);
    auto afterCold = prepare(taa, 1, 0, 2);
    check(afterCold.useHistory, "valid cold observation failed to seed next frame");
    taa.settleTemporalFrame(1, false, false);
    auto cutGeneration = prepare(taa, 1, 0, 2, true, true, velocity, 10);
    check(!cutGeneration.useHistory, "generation change used a valid predecessor");
    taa.settleTemporalFrame(1, false, false);
    auto badContent = prepare(taa, 1, 0, 2, true, false);
    check(!badContent.useHistory, "invalid content used a valid predecessor");
    taa.settleTemporalFrame(1, false, false);
    auto missing = prepare(taa, 2, 0, 2, true, true, VK_NULL_HANDLE);
    check(!missing.useHistory && taa.boundHistory == hdr, "missing velocity did not force cold");
    record(taa, 2, 0); taa.settleTemporalFrame(2, true, true);
    auto following = prepare(taa, 0, 0, 3);
    check(!following.useHistory, "missing velocity observation seeded reusable history");
    taa.settleTemporalFrame(0, false, false);
    sink = {};
    taa.stageBypass(1, 0, 3, 9);
    check(taa.isBypassed(1, 0) && !taa.isBypassed(1, 1) && !taa.isBypassed(0, 0) &&
          !taa.isBypassed(3, 0) && sink.dispatches == 0 && sink.barriers.empty(),
          "bypass source selection or no-recording contract is wrong");
    check(post.resolveColorSource(1, 0).resourceName(names) == "hdr" &&
          post.resolveColorSource(1, 0).view == hdrOwner.target.view &&
          post.resolveColorSource(1, 1).resourceName(names) == "taa",
          "bypass graph name and descriptor view did not select the same eye-local HDR source");
    taa.settleTemporalFrame(1, false, false);
    check(taa.m_acceptedHistory[0].renderSequence == 2, "rejected bypass altered predecessor");
    check(!taa.isBypassed(1, 0), "settled rejection retained bypass selection");
    taa.stageBypass(1, 0, 3, 9); taa.settleTemporalFrame(1, true, true);
    check(!taa.m_acceptedHistory[0].valid && taa.m_acceptedHistory[0].renderSequence == 3,
          "accepted bypass did not invalidate predecessor");
    check(!taa.isBypassed(1, 0), "accepted bypass retained transient source selection");
    auto otherEye = prepare(taa, 0, 1, 4);
    check(!otherEye.useHistory && otherEye.currentHistory == handle<VkImage>(13), "view histories not isolated");
    taa.settleTemporalFrame(0, false, false);
    auto otherGeneration = prepare(taa, 0, 0, 4, true, true, velocity, 10);
    check(!otherGeneration.useHistory, "generation change used previous history");
    taa.settleTemporalFrame(0, false, false);
}
void missingRigidSeedsColdHistory() {
    TAAPass taa;
    prepare(taa, 0, 0, 1); record(taa, 0, 0); taa.settleTemporalFrame(0, true, true);
    // Supported content with no accepted rigid pose resolves cold but seeds
    // a reusable color predecessor for the next accepted frame.
    auto cold = prepare(taa, 1, 0, 2, false, true);
    check(!cold.useHistory && cold.priorHistory == VK_NULL_HANDLE,
          "missing rigid predecessor sampled warm history");
    record(taa, 1, 0);
    check(sink.useHistory == 0, "missing predecessor dispatch was not cold");
    taa.settleTemporalFrame(1, true, true);
    auto next = prepare(taa, 2, 0, 3, true, true);
    check(next.useHistory && next.priorHistory == cold.currentHistory,
          "accepted cold observation failed to seed reusable history");
    taa.settleTemporalFrame(2, false, false);
}
void unknown() {
    TAAPass taa;
    prepare(taa, 0, 0, 1); record(taa, 0, 0); taa.settleTemporalFrame(0, false, true);
    check(taa.m_temporalUncertain && taa.m_pendingHistory[0].historyWritten &&
          !taa.m_historyInitialized[0][0] && !taa.m_acceptedHistory[0].valid, "unknown did not retain recorded attempt");
    bool refused = false;
    try { prepare(taa, 1, 0, 1); } catch (const std::invalid_argument&) { refused = true; }
    check(refused, "unknown accepted later preparation");
    taa.settleTemporalFrame(0, true, true);
    check(taa.m_temporalUncertain && !taa.m_acceptedHistory[0].valid, "unknown was later committed");
    TAAPass bypass;
    bypass.stageBypass(1, 1, 1, 9); bypass.settleTemporalFrame(1, false, true);
    check(bypass.m_temporalUncertain && bypass.m_pendingHistory[bypass.key(1, 1)].valid,
          "unknown bypass discarded semantic candidate");
}
}
int main() {
    try { targetGeneration(); slotsAndRetry(); invalidAndBypass(); missingRigidSeedsColdHistory(); unknown(); std::printf("TAA submission history: %u checks passed\n", checks); }
    catch (const std::exception& e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; }
}
