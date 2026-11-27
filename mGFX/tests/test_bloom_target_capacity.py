"""Exercise BloomPass target generations with host Vulkan and descriptor sinks.

The fixture extracts the production methods and declaration so allocation and
publication stay under test. It uses the real shape contract and mip planner.
"""
from pathlib import Path
import os
import resource
import subprocess
import tempfile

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
#include "mgfx/CommittedShaderArtifacts.h"
#include <bit>
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

namespace sink {
std::uintptr_t next = 1;
std::set<std::uintptr_t> images, memories, views;
std::map<VkDescriptorSet, VkImageView> bindings;
std::vector<std::pair<VkDescriptorSet, uint32_t>> destinations;
std::map<VkImage, VkExtent3D> extents;
int failKind = 0, failAfter = 0, writes = 0, commands = 0;
bool fail(int kind) { return kind == failKind && --failAfter == 0; }
template<class T> T handle() { return reinterpret_cast<T>(next++); }
template<class T> std::uintptr_t id(T value) { return reinterpret_cast<std::uintptr_t>(value); }
}
extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSampler(VkDevice, const VkSamplerCreateInfo*, const VkAllocationCallbacks*, VkSampler* out) { *out = sink::handle<VkSampler>(); return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice, const VkImageCreateInfo* i, const VkAllocationCallbacks*, VkImage* out) {
    if (sink::fail(1)) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    *out = sink::handle<VkImage>(); sink::images.insert(sink::id(*out)); sink::extents[*out] = i->extent; return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice, VkImage image, const VkAllocationCallbacks*) { assert(sink::images.erase(sink::id(image)) == 1); sink::extents.erase(image); }
VKAPI_ATTR void VKAPI_CALL vkGetImageMemoryRequirements(VkDevice, VkImage, VkMemoryRequirements* r) { r->size = 64; r->memoryTypeBits = 1; }
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice, const VkMemoryAllocateInfo*, const VkAllocationCallbacks*, VkDeviceMemory* out) {
    if (sink::fail(2)) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    *out = sink::handle<VkDeviceMemory>(); sink::memories.insert(sink::id(*out)); return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice, VkDeviceMemory memory, const VkAllocationCallbacks*) { assert(sink::memories.erase(sink::id(memory)) == 1); }
VKAPI_ATTR VkResult VKAPI_CALL vkBindImageMemory(VkDevice, VkImage, VkDeviceMemory, VkDeviceSize) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice, const VkImageViewCreateInfo* i, const VkAllocationCallbacks*, VkImageView* out) {
    int kind = i->subresourceRange.levelCount == 1 ? 3 : 4;
    // Distinguish a one-level full view from its preceding mip view.
    static VkImage last{}; static unsigned perImage = 0;
    if (last != i->image) { last = i->image; perImage = 0; }
    ++perImage;
    if (i->subresourceRange.levelCount == 1 && sink::extents.at(i->image).width == 1 && sink::extents.at(i->image).height == 1 && perImage == 2) kind = 4;
    if (sink::fail(kind)) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    *out = sink::handle<VkImageView>(); sink::views.insert(sink::id(*out)); return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice, VkImageView view, const VkAllocationCallbacks*) { assert(sink::views.erase(sink::id(view)) == 1); }
VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, uint32_t n, const VkWriteDescriptorSet* w, uint32_t, const VkCopyDescriptorSet*) {
    for (uint32_t i = 0; i < n; ++i) { ++sink::writes; sink::destinations.emplace_back(w[i].dstSet, w[i].dstBinding); sink::bindings[w[i].dstSet] = w[i].pImageInfo->imageView; }
}
VKAPI_ATTR void VKAPI_CALL vkCmdBeginRendering(VkCommandBuffer, const VkRenderingInfo*) { ++sink::commands; }
VKAPI_ATTR void VKAPI_CALL vkCmdEndRendering(VkCommandBuffer) { ++sink::commands; }
VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t, uint32_t, const VkDescriptorSet*, uint32_t, const uint32_t*) { ++sink::commands; }
VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, uint32_t, uint32_t, const void*) { ++sink::commands; }
VKAPI_ATTR void VKAPI_CALL vkCmdDraw(VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) { ++sink::commands; }
}
#define VK_CHECK(x) do { if ((x) != VK_SUCCESS) throw std::runtime_error("injected Vulkan failure"); } while (false)
namespace mgfx {
namespace pbr {
// PLANNER
struct BloomPushConstantBlock {};
inline BloomPushConstantBlock packBloomExtractPushConstants(unsigned, unsigned, float) { return {}; }
inline BloomPushConstantBlock packBloomDownsamplePushConstants(unsigned, unsigned) { return {}; }
inline BloomPushConstantBlock packBloomUpsamplePushConstants(unsigned, unsigned, float) { return {}; }
}
namespace vk {
struct FrameContext {};
struct Device { VkDevice logical() const { return reinterpret_cast<VkDevice>(1); } VkPhysicalDeviceMemoryProperties memoryProps() const { return {}; } };
struct Context {
    Device d;
    Device& device() { return d; }
    VkResult allocateMemory(const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* cb, VkDeviceMemory* out) {
        return vkAllocateMemory(d.logical(), info, cb, out);
    }
    void freeMemory(VkDeviceMemory mem, const VkAllocationCallbacks* cb = nullptr) {
        vkFreeMemory(d.logical(), mem, cb);
    }
};
inline uint32_t findMemoryType(VkPhysicalDeviceMemoryProperties, uint32_t, VkMemoryPropertyFlags) { return 0; }
struct DescriptorSetLayoutBuilder { DescriptorSetLayoutBuilder& addBinding(uint32_t, VkDescriptorType, VkShaderStageFlags) { return *this; } VkDescriptorSetLayout build(VkDevice) { return sink::handle<VkDescriptorSetLayout>(); } };
struct DescriptorAllocator { VkDescriptorSet allocate(VkDescriptorSetLayout) { return sink::handle<VkDescriptorSet>(); } };
struct Pipeline { void bindAndSetViewport(VkCommandBuffer, VkExtent2D) { ++sink::commands; } static void setViewportAndScissor(VkCommandBuffer, VkExtent2D) { ++sink::commands; } VkPipelineLayout layout() const { return reinterpret_cast<VkPipelineLayout>(1); } };
}
struct IRenderPass { virtual ~IRenderPass() = default; virtual void prepare() = 0; virtual void cleanup() = 0; virtual void execute(const vk::FrameContext&) = 0; virtual void validate(std::vector<std::string>&) const = 0; };
inline void recordImageTransitionMip(VkCommandBuffer, VkImage, uint32_t, VkImageLayout, VkImageLayout, VkPipelineStageFlags2, VkAccessFlags2, VkPipelineStageFlags2, VkAccessFlags2) { ++sink::commands; }
namespace engine_priv { inline void recordImageTransitionMip(VkCommandBuffer, VkImage, uint32_t, VkImageLayout, VkImageLayout, VkPipelineStageFlags2, VkAccessFlags2, VkPipelineStageFlags2, VkAccessFlags2) { ++sink::commands; } }
}
'''

EXTRA = r'''
namespace mgfx {
BloomPass::BloomPass(vk::Context* c, vk::DescriptorAllocator* a, const BloomPassConfig& cfg) : m_ctx(c), m_descAlloc(a), m_cfg(cfg) { m_sampler = reinterpret_cast<VkSampler>(1); m_setLayout = reinterpret_cast<VkDescriptorSetLayout>(1); if (cfg.enabled) { m_combinePipeline = std::make_unique<vk::Pipeline>(); m_additivePipeline = std::make_unique<vk::Pipeline>(); } }
BloomPass::~BloomPass() { discardPreparedTargets(); for (auto& target : m_targets) destroyTargetImages(target); }
void BloomPass::prepare() {} void BloomPass::cleanup() {} void BloomPass::execute(const vk::FrameContext&) {} void BloomPass::validate(std::vector<std::string>&) const {}
void BloomPass::ensureRuntimeResources(const std::vector<VkImageView>& views, VkExtent2D extent) { if (!m_cfg.enabled) return; if (views.size() != resourceCount() || !extent.width || !extent.height) throw std::runtime_error("invalid sources"); if (m_sourceSets.empty()) { for (std::size_t i = 0; i < resourceCount(); ++i) m_sourceSets.push_back(m_descAlloc->allocate(m_setLayout)); m_sourceViews.resize(resourceCount()); } publishSourceDescriptors(views, extent); }
VkFormat BloomPass::resolveBloomFormat() const noexcept { return m_cfg.hdrFormat; }
}
'''

HARNESS = r'''
using namespace mgfx;
using PostSets = std::vector<VkDescriptorSet>;
using ImageViews = std::vector<VkImageView>;
static_assert(std::is_same_v<decltype(static_cast<void (BloomPass::*)(VkExtent2D, const ImageViews&, const PostSets&)>(&BloomPass::initialize)), void (BloomPass::*)(VkExtent2D, const ImageViews&, const PostSets&)>);
static_assert(std::is_same_v<decltype(static_cast<void (BloomPass::*)(const SceneTargetShape&, const ImageViews&, const PostSets&)>(&BloomPass::initialize)), void (BloomPass::*)(const SceneTargetShape&, const ImageViews&, const PostSets&)>);
static_assert(std::is_same_v<decltype(static_cast<void (BloomPass::*)(VkExtent2D, const PostSets&)>(&BloomPass::recreateTargetsIfNeeded)), void (BloomPass::*)(VkExtent2D, const PostSets&)>);
static_assert(std::is_same_v<decltype(static_cast<void (BloomPass::*)(const SceneTargetShape&, const PostSets&)>(&BloomPass::recreateTargetsIfNeeded)), void (BloomPass::*)(const SceneTargetShape&, const PostSets&)>);
static_assert(std::is_same_v<decltype(&BloomPass::stubPostDescriptor), void (BloomPass::*)(const PostSets&, VkDescriptorImageInfo)>);
static_assert(std::is_same_v<decltype(&BloomPass::validateTargetPublication), void (BloomPass::*)(const PostSets&) const>);
static_assert(std::is_same_v<decltype(&BloomPass::publishTargetDescriptors), void (BloomPass::*)(const PostSets&) noexcept>);
SceneTargetShape shape(unsigned views, unsigned w, unsigned h) { SceneTargetShape s{}; s.viewCount = views; for (unsigned i = 0; i < views && i < 2; ++i) s.viewExtents[i] = {w, h}; return s; }
std::vector<VkDescriptorSet> sets() { std::vector<VkDescriptorSet> v; for (int i = 0; i < 4; ++i) v.push_back(sink::handle<VkDescriptorSet>()); return v; }
std::vector<VkImageView> sources() { std::vector<VkImageView> v; for (int i = 0; i < 4; ++i) v.push_back(sink::handle<VkImageView>()); return v; }
auto postCache(const BloomPass& b) {
    std::vector<std::tuple<VkDescriptorSet, VkImageView, VkSampler>> cache;
    for (const auto& t : b.m_targets) cache.emplace_back(t.boundPostSet, t.boundPostFullView, t.boundPostSampler);
    return cache;
}
void checkPostWrites(std::size_t start, const PostSets& post, const BloomPass& b) {
    assert(sink::destinations.size() == start + post.size());
    for (std::size_t i = 0; i < post.size(); ++i) {
        assert(sink::destinations[start + i] == std::make_pair(post[i], pbr::kPostBloomBinding));
        assert(sink::bindings.at(post[i]) == b.m_targets[i].fullView);
    }
}
void check(BloomPass& b, const SceneTargetShape& s) {
    assert(b.targetShape() == s && b.m_targets.size() == 4);
    std::set<VkImage> images; std::set<VkImageView> views; std::set<VkDeviceMemory> memories;
    for (std::size_t i = 0; i < 4; ++i) {
        const auto ext = s.storageExtent(i % 2); const auto plan = pbr::computeBloomMipChainPlan(ext.width, ext.height, b.m_cfg.mipCount);
        const auto& t = b.m_targets[i]; assert(images.insert(t.image).second && views.insert(t.fullView).second && memories.insert(t.memory).second);
        assert(sink::extents.at(t.image).width == plan.baseExtent.width && sink::extents.at(t.image).height == plan.baseExtent.height);
        assert(t.mipCount == plan.mipCount);
        for (unsigned j = 0; j < t.mipCount; ++j) { assert(t.mips[j].width == plan.mips[j].width && t.mips[j].height == plan.mips[j].height); assert(sink::bindings.at(t.mips[j].sampleSet) == t.mips[j].view); }
    }
    // Every descriptor allocated for a target must remain safe after shrink.
    for (const auto& t : b.m_targets) for (const auto& m : t.mips) if (m.sampleSet && sink::bindings.contains(m.sampleSet)) assert(sink::views.contains(sink::id(sink::bindings.at(m.sampleSet))));
}
int main() {
    vk::Context ctx; vk::DescriptorAllocator alloc; BloomPassConfig cfg{}; BloomPass b(&ctx, &alloc, cfg); const auto post = sets(); const auto originalPost = post; auto src = sources();
    auto stereo = shape(2, 127, 65); auto mono = shape(1, 127, 65); auto next = shape(1, 99, 31);
    b.ensureRuntimeResources(src, stereo.extent(0)); b.recreateTargetsIfNeeded(stereo, post); check(b, stereo);
    b.recreateTargetsIfNeeded(mono, post); check(b, mono);
    auto oldShape = b.targetShape(); auto oldImages = sink::images; auto oldMemory = sink::memories; auto oldViews = sink::views; auto oldBindings = sink::bindings; int oldWrites = sink::writes;
    assert(!b.prepareTargetsIfNeeded(mono)); assert(sink::images == oldImages && sink::writes == oldWrites);
    assert(b.prepareTargetsIfNeeded(next)); assert(b.targetShape() == oldShape && sink::bindings == oldBindings);
    b.discardPreparedTargets(); assert(b.targetShape() == oldShape && sink::images == oldImages && sink::memories == oldMemory && sink::views == oldViews);
    for (int failure = 1; failure <= 4; ++failure) {
        sink::failKind = failure; sink::failAfter = 2; bool threw = false;
        try { b.prepareTargetsIfNeeded(next); } catch (const std::exception&) { threw = true; }
        sink::failKind = 0; assert(threw); assert(b.targetShape() == oldShape && sink::images == oldImages && sink::memories == oldMemory && sink::views == oldViews && sink::bindings == oldBindings);
    }
    auto invalid = shape(0, 0, 0); bool invalidRejected = false; try { invalidRejected = !b.prepareTargetsIfNeeded(invalid); } catch (const std::exception&) { invalidRejected = true; }
    assert(invalidRejected && b.targetShape() == oldShape && sink::images == oldImages);
    assert(b.prepareTargetsIfNeeded(next)); b.validateTargetPublication(post);
    assert(b.targetShape() == oldShape && sink::bindings == oldBindings);
    b.commitPreparedTargets(); assert(b.targetShape() == next && sink::bindings == oldBindings);
    b.publishTargetDescriptors(post); check(b, next);
    auto small = shape(1, 1, 3); b.recreateTargetsIfNeeded(small, post); check(b, small);
    b.refreshRuntimeState(src, small); auto out = b.prepareView(0, 0, src[0], small.extent(0)); assert(out.image == b.m_targets[0].image && out.extent.width == 1 && out.extent.height == 1);
    b.render(reinterpret_cast<VkCommandBuffer>(1), 0, 0); assert(sink::commands > 0);
    const int writes = sink::writes, commands = sink::commands; bool rejected = false;
    try { (void)b.prepareView(0, 1, src[1], small.extent(0)); } catch (const std::exception&) { rejected = true; } assert(rejected);
    rejected = false; try { b.render(reinterpret_cast<VkCommandBuffer>(1), 0, 1, sink::handle<VkImageView>()); } catch (const std::exception&) { rejected = true; } assert(rejected && sink::writes == writes && sink::commands == commands);
    // A standalone owner can publish new post sets later without reallocating targets.
    BloomPass standalone(&ctx, &alloc, cfg); standalone.initialize(mono, src[0]);
    const auto standaloneImages = sink::images; const auto standaloneMemories = sink::memories;
    const auto freshPost = sets(); const auto originalFresh = freshPost; int beforeWrites = sink::writes; auto startWrites = sink::destinations.size();
    standalone.recreateTargetsIfNeeded(mono, freshPost);
    assert(sink::images == standaloneImages && sink::memories == standaloneMemories && sink::writes == beforeWrites + 4);
    checkPostWrites(startWrites, freshPost, standalone); assert(freshPost == originalFresh);
    for (std::size_t i = 0; i < 4; ++i) assert(sink::bindings.at(freshPost[i]) == standalone.m_targets[i].fullView);
    const auto changedPost = sets(); const auto originalChanged = changedPost; beforeWrites = sink::writes;
    standalone.recreateTargetsIfNeeded(mono, changedPost);
    assert(sink::images == standaloneImages && sink::writes == beforeWrites + 4);
    for (std::size_t i = 0; i < 4; ++i) assert(sink::bindings.at(changedPost[i]) == standalone.m_targets[i].fullView);
    beforeWrites = sink::writes; standalone.recreateTargetsIfNeeded(mono, changedPost);
    assert(sink::images == standaloneImages && sink::writes == beforeWrites);
    // Extent-only compatibility starts with two views and preserves a committed mono capacity.
    BloomPass compat(&ctx, &alloc, cfg); const auto compatPost = sets(); const auto originalCompat = compatPost; auto compatSrc = sources();
    compat.initialize(VkExtent2D{17, 9}, compatSrc, compatPost); check(compat, shape(2, 17, 9));
    compat.recreateTargetsIfNeeded(shape(1, 17, 9), compatPost); check(compat, shape(1, 17, 9));
    compat.recreateTargetsIfNeeded(VkExtent2D{21, 11}, compatPost); check(compat, shape(1, 21, 11));
    auto bad = shape(2, 30, 20); bad.viewExtents[1] = {31, 20}; auto compatShape = compat.targetShape();
    rejected = false; try { compat.recreateTargetsIfNeeded(bad, compatPost); } catch (const std::exception&) { rejected = true; }
    assert(rejected && compat.targetShape() == compatShape);
    rejected = false; try { compat.refreshRuntimeState(compatSrc, shape(1, 55, 33)); } catch (const std::exception&) { rejected = true; }
    assert(rejected && compat.targetShape() == compatShape);
    compat.resize(shape(1, 23, 13), compatSrc[0]); check(compat, shape(1, 23, 13));
    for (std::size_t i = 0; i < 4; ++i) assert(sink::bindings.at(compatPost[i]) == compat.m_targets[i].fullView);
    // Exercise the shape initialize overload with a full const collection too.
    BloomPass shapeInit(&ctx, &alloc, cfg); const auto shapePost = sets(); const auto originalShapePost = shapePost;
    shapeInit.initialize(mono, src, shapePost); check(shapeInit, mono);
    for (std::size_t i = 0; i < shapePost.size(); ++i) assert(sink::bindings.at(shapePost[i]) == shapeInit.m_targets[i].fullView);
    // Validation and both recreate overloads reject incomplete post collections
    // before publishing or changing the accepted generation and post cache.
    const PostSets shortPost{post[0], post[1], post[2]};
    const PostSets nullPost{post[0], post[1], VK_NULL_HANDLE, post[3]};
    const auto acceptedShape = b.targetShape(); const auto acceptedImages = sink::images;
    const auto acceptedBindings = sink::bindings; const auto acceptedCache = postCache(b); const int acceptedWrites = sink::writes;
    for (const auto* invalidPost : {&shortPost, &nullPost}) {
        rejected = false; try { b.validateTargetPublication(*invalidPost); } catch (const std::exception&) { rejected = true; }
        assert(rejected && sink::writes == acceptedWrites && sink::bindings == acceptedBindings && postCache(b) == acceptedCache);
        rejected = false; try { b.recreateTargetsIfNeeded(shape(1, 37, 19), *invalidPost); } catch (const std::exception&) { rejected = true; }
        assert(rejected && b.targetShape() == acceptedShape && sink::images == acceptedImages && sink::writes == acceptedWrites && sink::bindings == acceptedBindings && postCache(b) == acceptedCache);
        rejected = false; try { b.recreateTargetsIfNeeded(VkExtent2D{37, 19}, *invalidPost); } catch (const std::exception&) { rejected = true; }
        assert(rejected && b.targetShape() == acceptedShape && sink::images == acceptedImages && sink::writes == acceptedWrites && sink::bindings == acceptedBindings && postCache(b) == acceptedCache);
    }
    const PostSets emptyPost; b.validateTargetPublication(emptyPost);
    b.publishTargetDescriptors(emptyPost); assert(sink::writes == acceptedWrites && postCache(b) == acceptedCache);
    // The stub helper requires a complete collection and writes in slot order.
    const VkDescriptorImageInfo stubInfo{sink::handle<VkSampler>(), sink::handle<VkImageView>(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    startWrites = sink::destinations.size(); b.stubPostDescriptor(post, stubInfo);
    assert(sink::destinations.size() == startWrites + post.size());
    for (std::size_t i = 0; i < post.size(); ++i) {
        assert(sink::destinations[startWrites + i] == std::make_pair(post[i], pbr::kPostBloomBinding));
        assert(sink::bindings.at(post[i]) == stubInfo.imageView && b.m_targets[i].boundPostSet == post[i] && b.m_targets[i].boundPostFullView == stubInfo.imageView && b.m_targets[i].boundPostSampler == stubInfo.sampler);
    }
    startWrites = sink::destinations.size(); b.validateTargetPublication(post); b.publishTargetDescriptors(post); checkPostWrites(startWrites, post, b);
    assert(post == originalPost && freshPost == originalFresh && changedPost == originalChanged && compatPost == originalCompat && shapePost == originalShapePost);
    const int disabledWrites = sink::writes, disabledCommands = sink::commands; BloomPassConfig disabledCfg{}; disabledCfg.enabled = false; BloomPass disabled(&ctx, &alloc, disabledCfg); const auto before = sink::images; disabled.initialize(mono, src, post); assert(!disabled.m_combinePipeline && !disabled.m_additivePipeline); assert(!disabled.prepareTargetsIfNeeded(mono)); assert(sink::images == before);
    rejected = false; try { disabled.render(reinterpret_cast<VkCommandBuffer>(1), 0, 0, src[0]); } catch (const std::exception&) { rejected = true; } assert(rejected && sink::writes == disabledWrites && sink::commands == disabledCommands);
}
'''


def limit():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def run_fixture(out):
    cpp = (ROOT / "mGFX/src/BloomPass.cpp").read_text()
    header = (ROOT / "mGFX/src/BloomPass.h").read_text()
    header = "\n".join(line for line in header.splitlines() if not line.startswith("#"))
    header = header.replace("private:", "public:")
    signatures = [
        "void BloomPass::initialize(VkExtent2D",
        "void BloomPass::bindSourceDescriptor(",
        "void BloomPass::publishSourceDescriptors(",
        "void BloomPass::refreshRuntimeState(const std::vector<VkImageView>& sourceViews, VkExtent2D",
        "void BloomPass::stubPostDescriptor(", "void BloomPass::destroyTargetImages(", "void BloomPass::destroyGeneration(",
        "void BloomPass::discardPreparedTargets(", "void BloomPass::ensureTargetDescriptorCapacity(",
        "bool BloomPass::prepareTargetsIfNeeded(VkExtent2D", "bool BloomPass::prepareTargetsIfNeeded(const SceneTargetShape&",
        "void BloomPass::commitPreparedTargets(", "void BloomPass::validateTargetPublication(",
        "void BloomPass::publishTargetDescriptors(", "void BloomPass::recreateTargetsIfNeeded(\n        VkExtent2D",
        "BloomPass::Output BloomPass::prepareView(",
        "void BloomPass::render(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot)",
        "void BloomPass::initialize(const SceneTargetShape& targetShape,\n                           const std::vector",
        "void BloomPass::initialize(const SceneTargetShape& targetShape, VkImageView",
        "void BloomPass::resize(const SceneTargetShape&", "void BloomPass::ensureRuntimeResources(const std::vector<VkImageView>& hdrViews)",
        "void BloomPass::recreateTargetsIfNeeded(const SceneTargetShape&",
        "void BloomPass::render(VkCommandBuffer cmd, std::uint32_t frameIndex,\n",
        "void BloomPass::refreshRuntimeState(const std::vector<VkImageView>& hdrViews,\n",
        "void BloomPass::refreshRuntimeState()",
    ]
    planner = (ROOT / "mGFX/include/mgfx/pbr/BloomUniformPacker.h").read_text()
    schema = (ROOT / "mGFX/include/mgfx/pbr/RenderSchema.h").read_text()
    constants = "\n".join(next(line for line in schema.splitlines() if line.startswith("inline constexpr") and name in line) for name in ("kMaxBloomMips", "kBloomSrcBinding", "kPostBloomBinding"))
    plan = planner[planner.index("struct BloomMipExtent"):planner.index("[[nodiscard]] inline math::vec2")]
    stub = STUB.replace("// PLANNER", constants + "\n" + plan)
    helpers = function(cpp, "SceneTargetShape uniformBloomShape(") + "\n" + function(cpp, "void requireUniformBloomShape(")
    methods = "namespace mgfx {\n" + helpers + "\n" + "\n".join(function(cpp, s) for s in signatures) + "\n}\n"
    source = stub + header + EXTRA + methods + HARNESS
    baseline = (out / "fixture.cpp", out / "fixture")
    mutant = (out / "mutant.cpp", out / "mutant")
    env = os.environ.copy()
    env["TMPDIR"] = str(out)
    def run(code, expect_success, paths):
        src, binary = paths
        src.write_text(code)
        command = [os.environ.get("CXX", "c++"), "-std=c++23", "-UNDEBUG", "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined", "-fno-sanitize-recover=all", "-I", str(ROOT / "mGFX/include"), str(src), "-o", str(binary)]
        subprocess.run(command, cwd=ROOT, env=env, timeout=30, check=True)
        result = subprocess.run([str(binary)], cwd=ROOT, env=env, timeout=5, preexec_fn=limit, capture_output=True, text=True)
        if (result.returncode == 0) != expect_success:
            raise AssertionError(f"unexpected fixture result {result.returncode}: {result.stderr}")
        return result.stderr
    run(source, True, baseline)
    # Compile each mutation and require failure at the specific contract assertion.
    dormant = "const VkExtent2D targetExtent = active ? baseExtent : VkExtent2D{1, 1};"
    assert source.count(dormant) == 1
    message = run(source.replace(dormant, "const VkExtent2D targetExtent = baseExtent;"), False, mutant)
    assert "sink::extents.at(t.image).width == plan.baseExtent.width" in message, message
    private = "pending->targetShape = targetShape;"
    assert source.count(private) == 1
    message = run(source.replace(private, private + " m_targetShape = targetShape;"), False, mutant)
    assert "b.targetShape() == oldShape && sink::bindings == oldBindings" in message, message
    slot = "w.dstSet          = postSets[f];"
    assert source.count(slot) == 1
    message = run(source.replace(slot, "w.dstSet          = postSets[count - 1 - f];"), False, mutant)
    assert "sink::destinations[startWrites + i] == std::make_pair(post[i], pbr::kPostBloomBinding)" in message, message
    null_guard = "(!postSets.empty() && postSets[i] == VK_NULL_HANDLE)"
    assert source.count(null_guard) == 1
    message = run(source.replace(null_guard, "false"), False, mutant)
    assert "rejected && sink::writes == acceptedWrites && sink::bindings == acceptedBindings && postCache(b) == acceptedCache" in message, message
    print("Bloom target capacity host fixture passed")


def main():
    scratch_root = ROOT / "build-slice-checks"
    scratch_root.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="bloom-target-capacity-", dir=scratch_root) as out:
        run_fixture(Path(out))


if __name__ == "__main__":
    main()
