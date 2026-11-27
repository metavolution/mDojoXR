"""Exercise actual HDR generation methods with device-free allocation doubles."""
from pathlib import Path
import os
import resource
import signal
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def function(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 1
    for end in range(brace + 1, len(source)):
        depth += (source[end] == "{") - (source[end] == "}")
        if not depth:
            return source[start:end + 1]
    raise AssertionError("unclosed function " + signature)


STUB = r'''
#include <vulkan/vulkan.h>
#include "mgfx/SceneTargetShape.h"
#include "mgfx/OpaqueSceneCapturePolicy.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <limits>
#include <initializer_list>
#include <utility>
#include <tuple>
#include <memory>
#include <set>
#include <stdexcept>
#include <vector>

namespace mgfx {
namespace vk {
struct Device {
    VkSampleCountFlags colorMask = 5, depthMask = 5, resolvedColorMask = 1, sampledDepthMask = 1;
    bool maxResolve = true;
    bool captureSupported = true;
    bool intervalSupported = true;
    bool mixedDepthSupported = true;
    VkDeviceSize captureMaxBytes = 4096;
    VkDeviceSize intervalMaxBytes = 4096;
    VkDeviceSize mixedDepthMaxBytes = 4096;
    bool supportsOpaqueSceneCapture(VkFormat, VkExtent2D, VkExtent2D, std::uint32_t,
                                    bool, VkDeviceSize* maxBytes) const {
        *maxBytes = captureSupported ? captureMaxBytes : 0;
        return captureSupported;
    }
    bool supportsOpaqueDepthInterval(VkFormat depth, VkExtent2D, VkDeviceSize* maxBytes) const {
        *maxBytes = intervalSupported ? intervalMaxBytes : 0;
        return intervalSupported && depth == VK_FORMAT_D32_SFLOAT;
    }
    bool supportsCompositeTranslucentDepth(VkFormat depth, VkExtent2D, VkDeviceSize* maxBytes) const {
        *maxBytes = mixedDepthSupported ? mixedDepthMaxBytes : 0;
        return mixedDepthSupported && depth == VK_FORMAT_D32_SFLOAT;
    }
    VkSampleCountFlags imageSampleCounts(VkFormat, VkImageUsageFlags usage, VkExtent2D) const {
        if (usage == VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) return colorMask;
        if (usage == VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) return depthMask;
        if (usage == (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                      VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) return resolvedColorMask;
        if (usage == (VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT))
            return sampledDepthMask;
        return 0;
    }
    bool supportsConservativeDepthResolve() const { return maxResolve; }
};
struct Context { Device dev; Device& device() { return dev; } };
}
// CONFIG
struct HDRPass {
    struct Target { VkImage image{}; VkImageView view{}; VkDeviceMemory memory{}; VkExtent2D extent{};
                    VkDeviceSize opaqueAllocationBytes = 0; std::uint32_t mipLevels = 1; };
    struct TargetGeneration {
        HDRPassConfig cfg{}; VkExtent2D extent{};
        std::vector<Target> hdrTargets, colorRasterTargets, depthTargets, hzbDepthTargets, translucentDepthTargets, opaqueDepthTargets, normalTargets,
                            velocityTargets, opaqueSceneTargets;
    };
    vk::Context* m_ctx; HDRPassConfig m_cfg; VkExtent2D m_extent{}; SceneTargetShape m_targetShape{};
    std::uint64_t m_opaqueLiveBytes = 0, m_opaquePeakBytes = 0;
    std::vector<Target> m_hdrTargets, m_colorRasterTargets, m_depthTargets, m_hzbDepthTargets, m_translucentDepthTargets, m_opaqueDepthTargets, m_normalTargets,
                        m_velocityTargets, m_opaqueSceneTargets;
    std::unique_ptr<TargetGeneration> m_preparedTargets;
    std::set<std::uintptr_t> live; std::uintptr_t next = 1; int failAt = -1, calls = 0;
    struct Allocation { VkFormat format; VkImageUsageFlags usage; VkSampleCountFlagBits samples; VkExtent2D extent; std::uint32_t mipLevels; };
    std::vector<Allocation> allocations;
    explicit HDRPass(vk::Context* c):m_ctx(c) {}
    ~HDRPass() { discardPreparedTargets(); for (auto* v : {&m_hdrTargets, &m_colorRasterTargets,
        &m_depthTargets, &m_hzbDepthTargets, &m_translucentDepthTargets, &m_opaqueDepthTargets, &m_normalTargets, &m_velocityTargets, &m_opaqueSceneTargets}) {
        for (auto& t : *v) { destroyTarget(t); } }
        assert(live.empty()); }
    // KEY
    Target& hdrTarget(std::uint32_t frame, std::uint32_t view) { return m_hdrTargets[key(frame, view)]; }
    Target& depthTarget(std::uint32_t frame, std::uint32_t view) { return m_depthTargets.at(key(frame, view)); }
    // ACCESSORS
    void destroyTarget(Target& t) noexcept {
        if (t.image) { assert(live.erase(reinterpret_cast<std::uintptr_t>(t.image)) == 1); t.image = {}; }
        m_opaqueLiveBytes -= t.opaqueAllocationBytes; t.opaqueAllocationBytes = 0;
        t.view = {}; t.memory = {};
    }
    void destroyGeneration(TargetGeneration&) noexcept;
    void discardPreparedTargets() noexcept;
    bool prepareTargetsIfNeeded(VkExtent2D, const HDRPassConfig&);
    void commitPreparedTargets() noexcept;
    void initialize(VkExtent2D extent) { if (prepareTargetsIfNeeded(extent, m_cfg)) commitPreparedTargets(); }
    void initialize(const SceneTargetShape&);
    void resize(const SceneTargetShape&);
    bool recreateTargetsIfNeeded(VkExtent2D, const HDRPassConfig&);
    bool recreateTargetsIfNeeded(const SceneTargetShape&, const HDRPassConfig&);
    std::uint64_t opaqueSceneAllocationBytes() const noexcept;
    bool opaqueSceneTargetsAllocated() const noexcept;
    bool ensureOpaqueSceneTargets();
    bool refractionRuntimeResourcesAvailable() const;
    void allocImage(Target& t, VkExtent2D extent, VkFormat format, VkImageUsageFlags usage,
                    VkImageAspectFlags = VK_IMAGE_ASPECT_COLOR_BIT,
                    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT) {
        allocations.push_back({format, usage, samples, extent, 1}); ++calls;
        auto id = next++; t.image = reinterpret_cast<VkImage>(id); live.insert(id);
        if (calls == failAt) throw std::runtime_error("injected allocation failure");
        t.view = reinterpret_cast<VkImageView>(id); t.memory = reinterpret_cast<VkDeviceMemory>(id); t.extent = extent;
    }
    void allocImage(Target& t, VkFormat format, VkImageUsageFlags usage, VkExtent2D extent,
                    VkImageAspectFlags aspect, std::uint32_t mips, bool accountOpaque,
                    VkSampleCountFlagBits samples, VkDeviceSize maxBytes) {
        assert(samples == VK_SAMPLE_COUNT_1_BIT);
        allocImage(t, extent, format, usage, aspect);
        t.mipLevels = mips; allocations.back().mipLevels = mips;
        if (256 > maxBytes) throw std::runtime_error("image exceeds resource limit");
        if (accountOpaque) {
            t.opaqueAllocationBytes = 256;
            m_opaqueLiveBytes += 256;
            m_opaquePeakBytes = std::max(m_opaquePeakBytes, m_opaqueLiveBytes);
        }
    }
};
// IMPLEMENTATION
} // namespace mgfx
'''

HARNESS = r'''
// Check every fixed key and require independent ownership across all base families.
void checkMonoBaseFamilies(const mgfx::HDRPass& owner,
                           std::initializer_list<const std::vector<mgfx::HDRPass::Target>*> families,
                           VkExtent2D active) {
    std::set<VkImage> images; std::set<VkImageView> views; std::set<VkDeviceMemory> memories;
    for (const auto* family : families) {
        assert(family->size() == owner.m_cfg.framesInFlight * mgfx::PresentationResourceKey::kMaxViews);
        for (std::uint32_t frame = 0; frame < owner.m_cfg.framesInFlight; ++frame) {
            for (std::uint32_t view = 0; view < mgfx::PresentationResourceKey::kMaxViews; ++view) {
                const auto index = owner.key(frame, view);
                assert(index == frame * mgfx::PresentationResourceKey::kMaxViews + view);
                const auto& target = family->at(index);
                const auto expectedWidth = view == 0 ? active.width : 1u;
                const auto expectedHeight = view == 0 ? active.height : 1u;
                assert(target.extent.width == expectedWidth && target.extent.height == expectedHeight);
                assert(target.image && target.view && target.memory && images.insert(target.image).second &&
                       views.insert(target.view).second && memories.insert(target.memory).second);
            }
        }
    }
}

using TargetSnapshot = std::tuple<VkImage, VkImageView, VkDeviceMemory, std::uint32_t,
                                  std::uint32_t, std::uint32_t, VkDeviceSize>;
std::vector<TargetSnapshot> snapshot(
        std::initializer_list<const std::vector<mgfx::HDRPass::Target>*> families) {
    std::vector<TargetSnapshot> result;
    for (const auto* family : families)
        for (const auto& target : *family)
            result.emplace_back(target.image, target.view, target.memory, target.extent.width,
                                target.extent.height, target.mipLevels, target.opaqueAllocationBytes);
    return result;
}
std::vector<TargetSnapshot> acceptedImages(const mgfx::HDRPass& owner) {
    return snapshot({&owner.m_hdrTargets, &owner.m_colorRasterTargets, &owner.m_depthTargets,
                     &owner.m_hzbDepthTargets, &owner.m_translucentDepthTargets,
                     &owner.m_opaqueDepthTargets, &owner.m_normalTargets,
                     &owner.m_velocityTargets, &owner.m_opaqueSceneTargets});
}
std::vector<TargetSnapshot> candidateImages(const mgfx::HDRPass::TargetGeneration& candidate) {
    return snapshot({&candidate.hdrTargets, &candidate.colorRasterTargets, &candidate.depthTargets,
                     &candidate.hzbDepthTargets, &candidate.translucentDepthTargets,
                     &candidate.opaqueDepthTargets, &candidate.normalTargets,
                     &candidate.velocityTargets, &candidate.opaqueSceneTargets});
}

bool sameConfig(const mgfx::HDRPassConfig& a, const mgfx::HDRPassConfig& b) {
    return a.hdrFormat == b.hdrFormat && a.depthFormat == b.depthFormat &&
           a.framesInFlight == b.framesInFlight && a.refractionEnabled == b.refractionEnabled &&
           a.opaqueSceneCaptureMode == b.opaqueSceneCaptureMode &&
           a.normalGBufferRequired == b.normalGBufferRequired &&
           a.velocityBufferRequired == b.velocityBufferRequired && a.temporalWindPilot == b.temporalWindPilot &&
           a.hzbDepthRequired == b.hzbDepthRequired && a.samples == b.samples &&
           a.opaqueViewCount == b.opaqueViewCount && a.singleSampleTranslucency == b.singleSampleTranslucency &&
           a.viewCapacity == b.viewCapacity;
}

void checkMonoCapacity(mgfx::vk::Context& ctx) {
    using namespace mgfx;
    HDRPass owner(&ctx);
    const VkExtent2D initial{64, 32}, nextExtent{96, 48};
    HDRPassConfig cfg;
    cfg.viewCapacity = 1; cfg.opaqueViewCount = 1;
    cfg.normalGBufferRequired = true; cfg.velocityBufferRequired = true;
    assert(owner.prepareTargetsIfNeeded(initial, cfg));
    assert(!owner.m_targetShape.valid() && owner.m_hdrTargets.empty());
    owner.commitPreparedTargets();
    assert(owner.m_targetShape.viewCount == 1 && owner.m_targetShape.extent(0).width == initial.width);
    assert(owner.m_cfg.viewCapacity == 1 && owner.m_cfg.opaqueViewCount == 1 && owner.live.size() == 16);
    checkMonoBaseFamilies(owner, {&owner.m_hdrTargets, &owner.m_depthTargets,
                                 &owner.m_normalTargets, &owner.m_velocityTargets}, initial);
    auto calls = owner.calls;
    assert(!owner.prepareTargetsIfNeeded(initial, cfg) && owner.calls == calls);
    const auto acceptedShape = owner.m_targetShape;
    const auto accepted = acceptedImages(owner);

    auto four = cfg;
    four.normalGBufferRequired = false; four.velocityBufferRequired = false;
    four.samples = VK_SAMPLE_COUNT_4_BIT; four.hzbDepthRequired = true;
    four.singleSampleTranslucency = true; four.refractionEnabled = true;
    // Failure after each image handle was acquired must release every candidate.
    for (int allocation = 1; allocation <= 24; ++allocation) {
        owner.failAt = owner.calls + allocation;
        try { owner.prepareTargetsIfNeeded(nextExtent, four); assert(false); }
        catch (const std::runtime_error&) {}
        assert(owner.live.size() == 16 && acceptedImages(owner) == accepted &&
               owner.m_targetShape == acceptedShape && sameConfig(owner.m_cfg, cfg) && !owner.m_preparedTargets &&
               owner.m_opaqueLiveBytes == 0);
    }
    owner.failAt = -1;
    assert(owner.prepareTargetsIfNeeded(nextExtent, four));
    assert(owner.m_preparedTargets && owner.live.size() == 40 && acceptedImages(owner) == accepted &&
           owner.m_targetShape == acceptedShape && sameConfig(owner.m_cfg, cfg));

    // Invalid requests must neither allocate nor discard an already prepared candidate.
    for (const auto& [capacity, opaque] : {std::pair{0u, 1u}, {3u, 1u}, {1u, 0u}, {1u, 2u}, {2u, 3u}}) {
        auto invalid = four; invalid.viewCapacity = capacity; invalid.opaqueViewCount = opaque;
        for (const auto invalidExtent : {VkExtent2D{0, 0}, nextExtent}) {
            calls = owner.calls;
            try { owner.prepareTargetsIfNeeded(invalidExtent, invalid); assert(false); }
            catch (const std::invalid_argument&) {}
            assert(owner.calls == calls && owner.m_preparedTargets && owner.live.size() == 40 &&
                   acceptedImages(owner) == accepted && owner.m_targetShape == acceptedShape &&
                   sameConfig(owner.m_cfg, cfg));
        }
    }
    owner.discardPreparedTargets();
    assert(!owner.m_preparedTargets && owner.live.size() == 16 && acceptedImages(owner) == accepted &&
           owner.m_targetShape == acceptedShape && sameConfig(owner.m_cfg, cfg) && owner.m_opaqueLiveBytes == 0);
    assert(owner.prepareTargetsIfNeeded(nextExtent, four));
    const auto candidate = candidateImages(*owner.m_preparedTargets);
    assert(owner.m_targetShape == acceptedShape && acceptedImages(owner) == accepted);
    owner.commitPreparedTargets();
    assert(!owner.m_preparedTargets && sameConfig(owner.m_cfg, four) &&
           owner.m_cfg.viewCapacity == 1 && owner.m_targetShape.viewCount == 1 &&
           owner.m_targetShape.extent(0).width == nextExtent.width &&
           owner.m_targetShape.extent(0).height == nextExtent.height &&
           acceptedImages(owner) == candidate && acceptedImages(owner) != accepted && owner.live.size() == 24);
    checkMonoBaseFamilies(owner, {&owner.m_hdrTargets, &owner.m_colorRasterTargets, &owner.m_depthTargets,
                                 &owner.m_hzbDepthTargets, &owner.m_translucentDepthTargets}, nextExtent);
    assert(owner.m_opaqueSceneTargets.size() == 4 && owner.m_opaqueDepthTargets.size() == 4);
    for (std::size_t i = 0; i < 4; ++i) {
        const auto& capture = owner.m_opaqueSceneTargets[i];
        const auto& interval = owner.m_opaqueDepthTargets[i];
        assert(bool(capture.image) == (i % 2 == 0) && bool(interval.image) == (i % 2 == 0));
        if (i % 2 == 0) {
            assert(capture.extent.width == 48 && capture.extent.height == 24 && capture.mipLevels == 3);
            assert(interval.extent.width == nextExtent.width && interval.extent.height == nextExtent.height);
        }
    }
    calls = owner.calls;
    assert(!owner.prepareTargetsIfNeeded(nextExtent, four) && owner.calls == calls);
    auto stereo = four; stereo.viewCapacity = 2;
    assert(owner.prepareTargetsIfNeeded(nextExtent, stereo)); owner.commitPreparedTargets();
    assert(owner.m_targetShape.viewCount == 2 && owner.m_hdrTargets[1].extent.width == nextExtent.width);
    assert(owner.prepareTargetsIfNeeded(nextExtent, four)); owner.commitPreparedTargets();
    assert(owner.m_targetShape.viewCount == 1);
    checkMonoBaseFamilies(owner, {&owner.m_hdrTargets, &owner.m_colorRasterTargets, &owner.m_depthTargets,
                                 &owner.m_hzbDepthTargets, &owner.m_translucentDepthTargets}, nextExtent);
}

int main() {
    using namespace mgfx;
    vk::Context ctx; checkMonoCapacity(ctx); HDRPass owner(&ctx); VkExtent2D extent{64, 32}; HDRPassConfig one;
    {
        HDRPass fresh(&ctx);
        SceneTargetShape shape{}; shape.viewCount = 2;
        for (auto& ext : shape.viewExtents) ext = extent;
        fresh.failAt = 1;
        try { fresh.initialize(shape); assert(false); } catch (const std::runtime_error&) {}
        assert(!fresh.m_targetShape.valid() && fresh.live.empty());
        fresh.failAt = -1; fresh.initialize(shape);
        assert(fresh.m_targetShape == shape && fresh.live.size() == 8);
    }
    assert(owner.prepareTargetsIfNeeded(extent, one)); owner.commitPreparedTargets();
    const auto oldShape = owner.m_targetShape;
    assert(oldShape.viewCount == 2 && oldShape.extent(0).width == 64 && oldShape.extent(1).height == 32);
    assert(owner.live.size() == 8 && owner.m_colorRasterTargets.empty() && owner.m_hzbDepthTargets.empty());
    assert(&owner.colorRasterTargets() == &owner.m_hdrTargets);
    assert(&owner.colorRasterTarget(1, 1) == &owner.hdrTarget(1, 1));
    assert(&owner.hzbDepthTargets() == &owner.m_depthTargets);
    assert(&owner.hzbDepthTarget(1, 1) == &owner.depthTarget(1, 1));
    assert(&owner.translucentDepthTargets() == &owner.m_depthTargets);
    assert(&owner.translucentDepthTarget(1, 1) == &owner.depthTarget(1, 1));
    assert(&owner.opaqueDepthTargets() == &owner.m_depthTargets);
    assert(&owner.opaqueDepthTarget(1, 1) == &owner.depthTarget(1, 1));
    auto old = owner.m_hdrTargets[0].image;
    auto four = one; four.samples = VK_SAMPLE_COUNT_4_BIT; four.hzbDepthRequired = true;
    auto refused = [&] {
        const auto before = owner.calls;
        try { owner.prepareTargetsIfNeeded(extent, four); assert(false); } catch (const std::runtime_error&) {}
        assert(owner.calls == before && owner.live.size() == 8 && owner.m_hdrTargets[0].image == old);
    };
    ctx.dev.depthMask = 1; refused(); ctx.dev.depthMask = 5;
    ctx.dev.colorMask = 1; refused(); ctx.dev.colorMask = 5;
    ctx.dev.resolvedColorMask = 0; refused(); ctx.dev.resolvedColorMask = 1;
    ctx.dev.sampledDepthMask = 0; refused(); ctx.dev.sampledDepthMask = 1;
    ctx.dev.maxResolve = false; refused(); ctx.dev.maxResolve = true;
    auto invalid = four; invalid.depthFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;
    try { owner.prepareTargetsIfNeeded(extent, invalid); assert(false); } catch (const std::invalid_argument&) {}
    assert(owner.live.size() == 8 && owner.m_hdrTargets[0].image == old);
    // Each image creation can fail after obtaining an image handle. This
    // includes all four HZB targets, the last family in this recipe.
    for (int allocation = 1; allocation <= 16; ++allocation) {
        owner.failAt = owner.calls + allocation;
        try { owner.prepareTargetsIfNeeded(extent, four); assert(false); } catch (const std::runtime_error&) {}
        assert(owner.live.size() == 8 && owner.m_hdrTargets[0].image == old &&
               owner.m_cfg.samples == one.samples && !owner.m_preparedTargets);
    }
    owner.failAt = -1; owner.allocations.clear();
    assert(owner.prepareTargetsIfNeeded(extent, four));
    assert(owner.live.size() == 24 && owner.m_cfg.samples == one.samples && owner.m_targetShape == oldShape);
    int hzbCount = 0;
    for (auto a : owner.allocations) {
        if (a.samples == VK_SAMPLE_COUNT_4_BIT)
            assert(a.usage == (a.format == four.hdrFormat ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
                                                          : VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT));
        else if (a.format == four.depthFormat) {
            ++hzbCount;
            assert(a.samples == VK_SAMPLE_COUNT_1_BIT && a.usage ==
                (VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT));
        } else assert(a.samples == VK_SAMPLE_COUNT_1_BIT && a.format == four.hdrFormat &&
            a.usage == (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT));
    }
    assert(hzbCount == 4);
    owner.discardPreparedTargets();
    assert(owner.live.size() == 8 && owner.m_hdrTargets[0].image == old);
    assert(owner.prepareTargetsIfNeeded(extent, four)); owner.commitPreparedTargets();
    assert(owner.live.size() == 16 && owner.m_cfg.samples == four.samples);
    assert(&owner.colorRasterTargets() == &owner.m_colorRasterTargets);
    assert(&owner.hzbDepthTargets() == &owner.m_hzbDepthTargets);
    assert(&owner.translucentDepthTargets() == &owner.m_depthTargets);
    assert(owner.hzbDepthTarget(0, 0).image != owner.depthTarget(0, 0).image);
    assert(owner.hzbDepthTarget(0, 0).view != owner.depthTarget(0, 0).view);
    assert(owner.colorRasterTarget(0, 0).image != owner.hdrTarget(0, 0).image);
    assert(!owner.prepareTargetsIfNeeded(extent, four) && owner.m_targetShape == oldShape);
    assert(!owner.prepareTargetsIfNeeded({0, 0}, four) && owner.m_targetShape == oldShape);
    invalid = four; invalid.normalGBufferRequired = true;
    try { owner.prepareTargetsIfNeeded(extent, invalid); assert(false); } catch (const std::invalid_argument&) {}
    assert(owner.live.size() == 16 && owner.m_cfg.samples == four.samples);
    auto priorDepth = owner.hzbDepthTarget(0, 0).image;
    VkExtent2D resized{128, 48};
    owner.failAt = owner.calls + 16;
    try { owner.prepareTargetsIfNeeded(resized, four); assert(false); } catch (const std::runtime_error&) {}
    assert(owner.live.size() == 16 && owner.hzbDepthTarget(0, 0).image == priorDepth && owner.m_extent.width == 64 && owner.m_targetShape == oldShape);
    owner.failAt = -1;
    assert(owner.prepareTargetsIfNeeded(resized, four)); owner.commitPreparedTargets();
    assert(owner.live.size() == 16 && owner.hzbDepthTarget(0, 0).image != priorDepth && owner.m_extent.width == 128);
    assert(owner.m_targetShape.extent(1).width == 128 && owner.m_targetShape.extent(1).height == 48);
    auto noHzb = four; noHzb.hzbDepthRequired = false;
    assert(owner.prepareTargetsIfNeeded(resized, noHzb)); owner.commitPreparedTargets();
    assert(owner.live.size() == 12 && owner.m_hzbDepthTargets.empty());
    assert(owner.prepareTargetsIfNeeded(resized, one)); owner.commitPreparedTargets();
    assert(owner.live.size() == 8 && owner.m_colorRasterTargets.empty() && owner.m_hzbDepthTargets.empty());
    assert(&owner.hzbDepthTargets() == &owner.m_depthTargets);

    const auto acceptedShape = owner.m_targetShape;
    auto badShape = acceptedShape; badShape.viewCount = 1;
    try { owner.resize(badShape); assert(false); } catch (const std::invalid_argument&) {}
    badShape = acceptedShape; badShape.viewExtents[1].width++;
    try { owner.recreateTargetsIfNeeded(badShape, one); assert(false); } catch (const std::invalid_argument&) {}
    assert(owner.m_targetShape == acceptedShape && owner.live.size() == 8);
    assert(!owner.recreateTargetsIfNeeded(acceptedShape, one));
    auto requestedShape = acceptedShape;
    for (auto& ext : requestedShape.viewExtents) ext = {256, 96};
    owner.failAt = owner.calls + 1;
    try { owner.resize(requestedShape); assert(false); } catch (const std::runtime_error&) {}
    assert(owner.m_targetShape == acceptedShape && owner.live.size() == 8);
    owner.failAt = -1; owner.resize(requestedShape);
    assert(owner.m_targetShape == requestedShape && owner.live.size() == 8);

    auto refractive = one; refractive.refractionEnabled = true;
    ctx.dev.captureSupported = false;
    try { owner.prepareTargetsIfNeeded({256,96}, refractive); assert(false); } catch (const std::runtime_error&) {}
    assert(owner.m_targetShape == requestedShape && owner.live.size() == 8 && owner.m_opaqueLiveBytes == 0);
    ctx.dev.captureSupported = true;
    ctx.dev.captureMaxBytes = 255;
    try { owner.prepareTargetsIfNeeded({256,96}, refractive); assert(false); } catch (const std::runtime_error&) {}
    assert(owner.m_targetShape == requestedShape && owner.live.size() == 8 && owner.m_opaqueLiveBytes == 0);
    ctx.dev.captureMaxBytes = 4096;
    owner.failAt = owner.calls + 11; // fail in the third opaque allocation
    try { owner.prepareTargetsIfNeeded({256, 96}, refractive); assert(false); } catch (const std::runtime_error&) {}
    assert(owner.m_targetShape == requestedShape && owner.live.size() == 8 && owner.m_opaqueLiveBytes == 0);
    owner.failAt = -1; owner.allocations.clear();
    assert(owner.prepareTargetsIfNeeded({256, 96}, refractive));
    assert(owner.opaqueSceneAllocationBytes() == 0 && owner.m_opaqueLiveBytes == 1024);
    owner.commitPreparedTargets();
    assert(owner.opaqueSceneAllocationBytes() == 1024 && owner.m_opaqueLiveBytes == 1024);
    for (const auto& target : owner.m_opaqueSceneTargets) assert(target.image && target.view &&
        target.extent.width == 128 && target.extent.height == 48 && target.mipLevels == 3);
    for (const auto& a : owner.allocations) if (a.usage == (VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT))
        assert(a.extent.width == 128 && a.extent.height == 48 && a.mipLevels == 3);
    assert(owner.prepareTargetsIfNeeded({256, 96}, refractive) == false);
    auto reference = refractive; reference.opaqueSceneCaptureMode = OpaqueSceneCaptureMode::FullResolutionReference;
    auto oldCapture = owner.m_opaqueSceneTargets[0].image;
    for (int allocation = 1; allocation <= 12; ++allocation) {
        owner.failAt = owner.calls + allocation;
        try { owner.prepareTargetsIfNeeded({256,96}, reference); assert(false); } catch (const std::runtime_error&) {}
        assert(owner.m_opaqueSceneTargets[0].image == oldCapture && owner.m_opaqueLiveBytes == 1024);
    }
    owner.failAt = -1;
    assert(owner.prepareTargetsIfNeeded({256,96}, reference)); owner.commitPreparedTargets();
    assert(owner.m_opaqueSceneTargets[0].image != oldCapture && owner.m_opaqueSceneTargets[0].extent.width == 256 &&
           owner.m_opaqueSceneTargets[0].extent.height == 96 && owner.m_opaqueSceneTargets[0].mipLevels == 3);
    assert(owner.prepareTargetsIfNeeded({256, 96}, one)); owner.commitPreparedTargets();
    assert(owner.opaqueSceneAllocationBytes() == 0 && owner.m_opaqueLiveBytes == 0);
    // Exercise the real lazy family method with an allocated scene generation.
    owner.m_cfg.refractionEnabled = true;
    for (int allocation = 1; allocation <= 4; ++allocation) {
        owner.failAt = owner.calls + allocation;
        try { owner.ensureOpaqueSceneTargets(); assert(false); } catch (const std::runtime_error&) {}
        assert(!owner.opaqueSceneTargetsAllocated() && owner.m_opaqueLiveBytes == 0 && owner.live.size() == 8);
    }
    owner.failAt = -1;
    ctx.dev.captureSupported = false;
    assert(!owner.ensureOpaqueSceneTargets() && owner.m_opaqueLiveBytes == 0);
    ctx.dev.captureSupported = true;
    assert(owner.ensureOpaqueSceneTargets() && owner.opaqueSceneTargetsAllocated() &&
           owner.refractionRuntimeResourcesAvailable() && owner.m_opaqueLiveBytes == 1024);
    assert(owner.m_opaqueSceneTargets[0].extent.width == 128 && owner.m_opaqueSceneTargets[0].mipLevels == 3);

    auto refractionFour = four; refractionFour.refractionEnabled = true;
    auto acceptedCapture = owner.m_opaqueSceneTargets[0].image;
    auto refusal = [&] {
        auto before = owner.calls;
        try { owner.prepareTargetsIfNeeded({256,96}, refractionFour); assert(false); } catch (const std::runtime_error&) {}
        assert(owner.calls == before && owner.m_opaqueSceneTargets[0].image == acceptedCapture && owner.m_opaqueLiveBytes == 1024);
    };
    ctx.dev.intervalSupported = false; refusal(); ctx.dev.intervalSupported = true;
    ctx.dev.intervalMaxBytes = 255;
    try { owner.prepareTargetsIfNeeded({256,96}, refractionFour); assert(false); } catch (const std::runtime_error&) {}
    assert(owner.m_opaqueSceneTargets[0].image == acceptedCapture && owner.m_opaqueLiveBytes == 1024 && owner.live.size() == 12);
    ctx.dev.intervalMaxBytes = 4096;
    for (int allocation = 1; allocation <= 24; ++allocation) {
        owner.failAt = owner.calls + allocation;
        try { owner.prepareTargetsIfNeeded({256,96}, refractionFour); assert(false); } catch (const std::runtime_error&) {}
        assert(owner.m_opaqueSceneTargets[0].image == acceptedCapture && owner.m_opaqueLiveBytes == 1024 && owner.live.size() == 12);
    }
    owner.failAt = -1; owner.allocations.clear();
    assert(owner.prepareTargetsIfNeeded({256,96}, refractionFour));
    assert(owner.m_opaqueLiveBytes == 3072); // accepted copy + 4 copy and 4 interval candidates
    owner.commitPreparedTargets();
    assert(owner.m_opaqueLiveBytes == 2048 && owner.opaqueSceneAllocationBytes() == 2048 && owner.live.size() == 24);
    assert(owner.opaqueDepthTarget(0,0).image != owner.depthTarget(0,0).image &&
           owner.opaqueDepthTarget(0,0).image != owner.hzbDepthTarget(0,0).image &&
           owner.opaqueDepthTarget(0,0).extent.width == 256 && owner.opaqueDepthTarget(0,0).mipLevels == 1);
    assert(owner.refractionRuntimeResourcesAvailable());
    int intervals=0, sampledRasterDepth=0;
    for (const auto& a : owner.allocations) {
        if (a.format == VK_FORMAT_R32G32_SFLOAT) {
            ++intervals; assert(a.samples == VK_SAMPLE_COUNT_1_BIT && a.usage ==
                (VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT));
        }
        if (a.format == VK_FORMAT_D32_SFLOAT && a.samples == VK_SAMPLE_COUNT_4_BIT) {
            ++sampledRasterDepth; assert(a.usage == (VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT));
        }
    }
    assert(intervals == 4 && sampledRasterDepth == 4);

    // Opaque view demand alone retains two full-size base views; only view zero
    // in each frame is admitted to the two optional opaque families.
    {
        HDRPass mono(&ctx);
        auto cfg = one; cfg.opaqueViewCount = 1; cfg.refractionEnabled = true;
        cfg.samples = VK_SAMPLE_COUNT_4_BIT;
        assert(mono.prepareTargetsIfNeeded(extent, cfg)); mono.commitPreparedTargets();
        assert(mono.opaqueViewActive(0) && !mono.opaqueViewActive(1) && !mono.opaqueViewActive(2));
        assert(mono.live.size() == 16 && mono.m_targetShape.viewCount == 2);
        assert(mono.m_hdrTargets.size() == 4 && mono.m_depthTargets.size() == 4 &&
               mono.m_colorRasterTargets.size() == 4 && mono.m_opaqueSceneTargets.size() == 4 &&
               mono.m_opaqueDepthTargets.size() == 4);
        for (int i = 0; i < 4; ++i) {
            assert(bool(mono.m_opaqueSceneTargets[i].image) == (i % 2 == 0));
            assert(bool(mono.m_opaqueDepthTargets[i].image) == (i % 2 == 0));
        }
        assert(mono.opaqueSceneTargetsAllocated() && mono.refractionRuntimeResourcesAvailable());
        assert(mono.opaqueSceneAllocationBytes() == 1024 && mono.m_opaqueLiveBytes == 1024 &&
               mono.m_opaquePeakBytes == 1024);
        const auto beforeCalls = mono.calls;
        assert(!mono.prepareTargetsIfNeeded(extent, cfg) && mono.calls == beforeCalls);
        const auto capture0 = mono.m_opaqueSceneTargets[0].image;
        const auto depth0 = mono.m_opaqueDepthTargets[0].image;
        VkExtent2D larger{96, 64};
        // Every candidate allocation failure preserves the accepted generation.
        for (int allocation = 1; allocation <= 16; ++allocation) {
            mono.failAt = mono.calls + allocation;
            try { mono.prepareTargetsIfNeeded(larger, cfg); assert(false); } catch (const std::runtime_error&) {}
            assert(mono.live.size() == 16 && mono.m_opaqueLiveBytes == 1024 &&
                   mono.m_opaqueSceneTargets[0].image == capture0 &&
                   mono.m_opaqueDepthTargets[0].image == depth0 && !mono.m_preparedTargets);
        }
        mono.failAt = -1; mono.m_opaquePeakBytes = mono.m_opaqueLiveBytes;
        assert(mono.prepareTargetsIfNeeded(larger, cfg));
        assert(mono.m_opaqueLiveBytes == 2048 && mono.m_opaquePeakBytes == 2048);
        auto invalidCount = cfg; invalidCount.opaqueViewCount = 0;
        try { mono.prepareTargetsIfNeeded({0, 0}, invalidCount); assert(false); } catch (const std::invalid_argument&) {}
        invalidCount.opaqueViewCount = 3;
        try { mono.prepareTargetsIfNeeded(larger, invalidCount); assert(false); } catch (const std::invalid_argument&) {}
        assert(mono.m_preparedTargets && mono.m_opaqueLiveBytes == 2048);
        mono.commitPreparedTargets();
        assert(mono.m_extent.width == 96 && mono.m_targetShape.extent(1).width == 96 &&
               mono.m_opaqueLiveBytes == 1024 && mono.m_opaquePeakBytes == 2048);
        assert(!mono.prepareTargetsIfNeeded(larger, cfg));
        // Retain the first capture while repairing a missing active frame.
        const auto retained = mono.m_opaqueSceneTargets[0].image;
        mono.destroyTarget(mono.m_opaqueSceneTargets[2]);
        assert(!mono.opaqueSceneTargetsAllocated() && !mono.refractionRuntimeResourcesAvailable());
        mono.failAt = mono.calls + 1;
        try { mono.ensureOpaqueSceneTargets(); assert(false); } catch (const std::runtime_error&) {}
        assert(mono.m_opaqueLiveBytes == 768 && mono.m_opaqueSceneTargets[0].image == retained);
        mono.failAt = -1;
        assert(mono.ensureOpaqueSceneTargets() && mono.refractionRuntimeResourcesAvailable() &&
               mono.m_opaqueSceneTargets[0].image == retained && mono.m_opaqueLiveBytes == 1024);
        mono.m_opaqueSceneTargets[1].view = reinterpret_cast<VkImageView>(1);
        assert(!mono.opaqueSceneTargetsAllocated() && !mono.ensureOpaqueSceneTargets());
        mono.m_opaqueSceneTargets[1].view = {};
        mono.m_opaqueDepthTargets[1].view = reinterpret_cast<VkImageView>(1);
        assert(!mono.refractionRuntimeResourcesAvailable());
        mono.m_opaqueDepthTargets[1].view = {};
        auto monoOne = cfg; monoOne.samples = VK_SAMPLE_COUNT_1_BIT;
        assert(mono.prepareTargetsIfNeeded(larger, monoOne)); mono.commitPreparedTargets();
        assert(mono.live.size() == 10 && mono.m_opaqueDepthTargets.empty() &&
               mono.m_opaqueLiveBytes == 512 && mono.refractionRuntimeResourcesAvailable());
        auto disabled = monoOne; disabled.refractionEnabled = false;
        assert(mono.prepareTargetsIfNeeded(larger, disabled)); mono.commitPreparedTargets();
        assert(mono.live.size() == 8 && mono.m_opaqueLiveBytes == 0 && mono.m_opaqueDepthTargets.empty());
        for (const auto& target : mono.m_opaqueSceneTargets) assert(!target.image && !target.view && !target.memory);
        assert(!mono.prepareTargetsIfNeeded(larger, disabled));
        mono.m_cfg.refractionEnabled = true;
        for (int allocation = 1; allocation <= 2; ++allocation) {
            mono.failAt = mono.calls + allocation;
            try { mono.ensureOpaqueSceneTargets(); assert(false); } catch (const std::runtime_error&) {}
            assert(mono.live.size() == 8 && mono.m_opaqueLiveBytes == 0 && !mono.opaqueSceneTargetsAllocated());
        }
        mono.failAt = -1;
        assert(mono.ensureOpaqueSceneTargets() && mono.m_opaqueLiveBytes == 512);
        mono.m_cfg.refractionEnabled = false;
        // Changing admitted demand is part of equality, even with capture disabled.
        auto full = disabled; full.opaqueViewCount = 2;
        assert(mono.prepareTargetsIfNeeded(larger, full)); mono.commitPreparedTargets();
        assert(mono.opaqueViewActive(1) && !mono.prepareTargetsIfNeeded(larger, full));
        full.refractionEnabled = true;
        assert(mono.prepareTargetsIfNeeded(larger, full)); mono.commitPreparedTargets();
        assert(mono.live.size() == 12 && mono.m_opaqueLiveBytes == 1024);
    }
    {
        HDRPass mixed(&ctx); HDRPassConfig scalar;
        scalar.singleSampleTranslucency = true; // 1x remains an alias.
        assert(mixed.prepareTargetsIfNeeded(extent, scalar)); mixed.commitPreparedTargets();
        assert(&mixed.translucentDepthTarget(1,1) == &mixed.depthTarget(1,1));
        auto cfg = scalar; cfg.samples = VK_SAMPLE_COUNT_4_BIT; cfg.opaqueViewCount = 1;
        const auto oldDepth = mixed.depthTarget(0,0).image;
        ctx.dev.mixedDepthSupported = false;
        try { mixed.prepareTargetsIfNeeded(extent, cfg); assert(false); } catch (const std::runtime_error&) {}
        assert(mixed.depthTarget(0,0).image == oldDepth && mixed.live.size() == 8);
        ctx.dev.mixedDepthSupported = true;
        ctx.dev.mixedDepthMaxBytes = 255;
        try { mixed.prepareTargetsIfNeeded(extent, cfg); assert(false); } catch (const std::runtime_error&) {}
        assert(mixed.depthTarget(0,0).image == oldDepth && mixed.live.size() == 8);
        ctx.dev.mixedDepthMaxBytes = 4096;
        mixed.failAt = mixed.calls + 16; // Final 1x depth target creation.
        try { mixed.prepareTargetsIfNeeded(extent, cfg); assert(false); } catch (const std::runtime_error&) {}
        assert(mixed.depthTarget(0,0).image == oldDepth && mixed.live.size() == 8);
        mixed.failAt = -1;
        mixed.allocations.clear();
        assert(mixed.prepareTargetsIfNeeded(extent, cfg));
        mixed.discardPreparedTargets();
        assert(mixed.depthTarget(0,0).image == oldDepth && mixed.live.size() == 8);
        mixed.allocations.clear();
        assert(mixed.prepareTargetsIfNeeded(extent, cfg)); mixed.commitPreparedTargets();
        assert(mixed.live.size() == 16 && mixed.m_translucentDepthTargets.size() == 4);
        for (unsigned i = 0; i < 4; ++i)
            assert(mixed.m_translucentDepthTargets[i].image &&
                   mixed.m_translucentDepthTargets[i].image != mixed.m_depthTargets[i].image);
        int minTargets = 0;
        for (const auto& a : mixed.allocations)
            if (a.format == VK_FORMAT_D32_SFLOAT && a.samples == VK_SAMPLE_COUNT_1_BIT) {
                ++minTargets; assert(a.usage == VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
            }
        assert(minTargets == 4 && mixed.m_opaqueLiveBytes == 0);
        assert(!mixed.prepareTargetsIfNeeded(extent, cfg));
    }
}
'''


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    source = (ROOT / "mGFX/src/HDRPass.cpp").read_text()
    header = (ROOT / "mGFX/src/HDRPass.h").read_text()
    bodies = "\n".join(function(source, marker) for marker in (
        "void validateHdrConfig(", "void validateUniformHdrShape(",
        "void HDRPass::initialize(const SceneTargetShape&", "void HDRPass::resize(const SceneTargetShape&",
        "void HDRPass::destroyGeneration(",
        "void HDRPass::discardPreparedTargets(", "bool HDRPass::prepareTargetsIfNeeded(",
        "void HDRPass::commitPreparedTargets(",
        "bool HDRPass::recreateTargetsIfNeeded(VkExtent2D", "bool HDRPass::recreateTargetsIfNeeded(const SceneTargetShape&",
        "std::uint64_t HDRPass::opaqueSceneAllocationBytes(",
        "bool HDRPass::opaqueSceneTargetsAllocated(", "bool HDRPass::ensureOpaqueSceneTargets(",
        "bool HDRPass::refractionRuntimeResourcesAvailable("))
    accessors = "\n".join(function(header, marker) for marker in (
        "bool opaqueViewActive(", "Target& colorRasterTarget(", "const std::vector<Target>& colorRasterTargets(",
        "Target& hzbDepthTarget(", "const std::vector<Target>& hzbDepthTargets(",
        "Target& translucentDepthTarget(", "const std::vector<Target>& translucentDepthTargets(",
        "Target& opaqueDepthTarget(", "const std::vector<Target>& opaqueDepthTargets("))
    output = ROOT / "build-slice-checks/water-detail/hdr-msaa-owner"
    output.mkdir(parents=True, exist_ok=True)
    cpp = output / "fixture.cpp"
    config = function(header, "struct HDRPassConfig {") + ";"
    key = function(header, "[[nodiscard]] std::size_t key(")
    fixture = (STUB.replace("// CONFIG", config).replace("// KEY", key)
               .replace("// ACCESSORS", accessors).replace("// IMPLEMENTATION", bodies) + HARNESS)
    cpp.write_text(fixture)
    exe = output / "fixture"
    flags = ["c++", "-std=c++23", "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined",
             "-fno-sanitize-recover=undefined", "-I", str(ROOT / "mGFX/include")]
    env = {**os.environ, "TMPDIR": str(output)}
    subprocess.run([*flags, str(cpp), "-o", str(exe)], check=True, cwd=ROOT, env=env, timeout=60)
    subprocess.run([str(exe)], check=True, cwd=ROOT, timeout=15)

    # The control changes only the extracted production mapping, not the test.
    # A compile error is a failed control, not evidence of mutation detection.
    mapping = "return slotExtents[index % PresentationResourceKey::kMaxViews];"
    assert fixture.count(mapping) == 1
    mutant_cpp = output / "mutant.cpp"
    mutant_exe = output / "mutant"
    mutant_cpp.write_text(fixture.replace(mapping, "(void)index; return slotExtents[0];"))
    subprocess.run([*flags, str(mutant_cpp), "-o", str(mutant_exe)], check=True,
                   cwd=ROOT, env=env, timeout=60)
    mutant = subprocess.run([str(mutant_exe)], cwd=ROOT, capture_output=True, text=True, timeout=15)
    assertion = "target.extent.width == expectedWidth && target.extent.height == expectedHeight"
    if mutant.returncode != -signal.SIGABRT or assertion not in mutant.stderr:
        raise AssertionError(f"wrong-extent control did not reach its intended assertion: "
                             f"exit={mutant.returncode}, stderr={mutant.stderr}")
    print("HDR MSAA owner transaction passed; wrong dormant extent compiled and failed its extent assertion")


if __name__ == "__main__":
    main()
