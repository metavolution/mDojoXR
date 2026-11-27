// Real TAAPass initialization and target lifecycle with device-free sinks.
#include "TAAPass.h"
#include "mgfx/vk/Common.h"

#include <cstdio>
#include <cstdlib>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#define REQUIRE(x, msg) do { if (!(x)) { std::fprintf(stderr, "%s (line %d): %s\n", msg, __LINE__, #x); std::exit(1); } } while (false)
#define CHECK(x) REQUIRE(x, "fixture check failed")

namespace {
template<class T> T handle(std::uintptr_t value) { return reinterpret_cast<T>(value); }
std::uintptr_t nextHandle = 30;
enum class Failure { None, Pipeline, Image, Fallback };
Failure failure = Failure::None;
int failAfter = 0;
int imageAttempts = 0, fallbackAttempts = 0;
int samplerCreates = 0, layoutCreates = 0, poolCreates = 0, pipelineAttempts = 0;
std::set<VkPipeline> pipelines;
std::set<VkSampler> samplers;
std::set<VkDescriptorSetLayout> layouts;
std::set<VkDescriptorPool> pools;
std::set<VkImage> images;
std::set<VkDeviceMemory> memories;
std::set<VkImageView> views;
std::vector<std::string> pipelinePaths;
std::string expectedPath(mgfx::TemporalDepthHistoryMode mode) {
    using mgfx::TemporalDepthHistoryMode;
    switch (mode) {
        case TemporalDepthHistoryMode::Disabled: return "shaders/taa.comp.spv";
        case TemporalDepthHistoryMode::PackedMotion: return "shaders/taa_depth.comp.spv";
        case TemporalDepthHistoryMode::SeparateExpectedDepth: return "shaders/taa_depth.comp.MGFX_TEMPORAL_SEPARATE_DEPTH_1.spv";
    }
    std::abort();
}
void empty(const mgfx::TAAPass& pass) {
    const auto report = pass.shaderArtifacts();
    REQUIRE(!pass.hasCommittedShaderArtifacts() && report.pipelineCount == 0 && report.paths.empty(),
            "uncommitted TAA must report no artifacts");
}
void committed(const mgfx::TAAPass& pass, mgfx::TemporalDepthHistoryMode mode) {
    const auto path = expectedPath(mode);
    auto report = pass.shaderArtifacts();
    REQUIRE(pass.hasCommittedShaderArtifacts() && report.pipelineCount == 1 &&
            report.paths == std::vector<std::string>{path}, "committed TAA path and pipeline count");
    REQUIRE(pipelines.size() == 1 && pipelinePaths == std::vector<std::string>{path},
            "TAA report must match live native pipeline path");
    report.pipelineCount = 0; report.paths.clear();
    REQUIRE(pass.shaderArtifacts().pipelineCount == 1 && pass.shaderArtifacts().paths == std::vector<std::string>{path},
            "TAA artifact copy must be independent");
}
template<class F> void rejected(F&& f) {
    bool threw = false;
    try { f(); } catch (const std::exception&) { threw = true; }
    CHECK(threw);
}
template<class F> void rejectedOneShot(F&& f) {
    bool caught = false;
    try { f(); } catch (const std::logic_error&) { caught = true; }
    REQUIRE(caught, "TAA initialization must reject a repeated native attempt");
}
void reset() {
    CHECK(pipelines.empty() && samplers.empty() && layouts.empty() && pools.empty() &&
          images.empty() && memories.empty() && views.empty());
    failure = Failure::None; failAfter = 0; imageAttempts = fallbackAttempts = 0;
    samplerCreates = layoutCreates = poolCreates = pipelineAttempts = 0; pipelinePaths.clear();
}
mgfx::SceneTargetShape shape(std::uint32_t viewsCount, std::uint32_t width, std::uint32_t height) {
    mgfx::SceneTargetShape s{}; s.viewCount = viewsCount;
    for (auto& e : s.viewExtents) e = {width, height};
    return s;
}
}

extern "C" {
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice, VkFormat, VkFormatProperties* out) {
    *out = {}; out->optimalTilingFeatures = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceImageFormatProperties(VkPhysicalDevice, VkFormat, VkImageType, VkImageTiling, VkImageUsageFlags, VkImageCreateFlags, VkImageFormatProperties* out) {
    *out = {}; out->maxExtent = {4096, 4096, 1}; out->maxMipLevels = 1; out->maxArrayLayers = 1;
    out->sampleCounts = VK_SAMPLE_COUNT_1_BIT; out->maxResourceSize = 1u << 24; return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSampler(VkDevice, const VkSamplerCreateInfo*, const VkAllocationCallbacks*, VkSampler* out) { ++samplerCreates; *out = handle<VkSampler>(++nextHandle); CHECK(samplers.insert(*out).second); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroySampler(VkDevice, VkSampler sampler, const VkAllocationCallbacks*) { CHECK(samplers.erase(sampler) == 1); }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo*, const VkAllocationCallbacks*, VkDescriptorSetLayout* out) { ++layoutCreates; *out = handle<VkDescriptorSetLayout>(++nextHandle); CHECK(layouts.insert(*out).second); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout layout, const VkAllocationCallbacks*) { CHECK(layouts.erase(layout) == 1); }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorPool(VkDevice, const VkDescriptorPoolCreateInfo*, const VkAllocationCallbacks*, VkDescriptorPool* out) { ++poolCreates; *out = handle<VkDescriptorPool>(++nextHandle); CHECK(pools.insert(*out).second); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorPool(VkDevice, VkDescriptorPool pool, const VkAllocationCallbacks*) { CHECK(pools.erase(pool) == 1); }
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateDescriptorSets(VkDevice, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* out) {
    for (std::uint32_t i = 0; i < info->descriptorSetCount; ++i) out[i] = handle<VkDescriptorSet>(++nextHandle);
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice, const VkImageCreateInfo* info, const VkAllocationCallbacks*, VkImage* out) {
    ++imageAttempts;
    const bool fallback = info->format == VK_FORMAT_R16G16_SFLOAT;
    if (fallback) ++fallbackAttempts;
    if ((failure == Failure::Image && failAfter-- == 0) || (failure == Failure::Fallback && fallback)) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    *out = handle<VkImage>(++nextHandle); CHECK(images.insert(*out).second); return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice, VkImage image, const VkAllocationCallbacks*) { CHECK(images.erase(image) == 1); }
VKAPI_ATTR void VKAPI_CALL vkGetImageMemoryRequirements(VkDevice, VkImage, VkMemoryRequirements* out) { *out = {}; out->size = 64; out->memoryTypeBits = 1; }
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice, const VkMemoryAllocateInfo*, const VkAllocationCallbacks*, VkDeviceMemory* out) { *out = handle<VkDeviceMemory>(++nextHandle); CHECK(memories.insert(*out).second); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice, VkDeviceMemory memory, const VkAllocationCallbacks*) { CHECK(memories.erase(memory) == 1); }
VKAPI_ATTR VkResult VKAPI_CALL vkBindImageMemory(VkDevice, VkImage, VkDeviceMemory, VkDeviceSize) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice, const VkImageViewCreateInfo*, const VkAllocationCallbacks*, VkImageView* out) { *out = handle<VkImageView>(++nextHandle); CHECK(views.insert(*out).second); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice, VkImageView view, const VkAllocationCallbacks*) { CHECK(views.erase(view) == 1); }
}

namespace mgfx::vk {
[[noreturn]] void throwVk(const char*, VkResult result, const char*, int) { throw VulkanError("injected Vulkan failure", result); }
Pipeline::Pipeline(Context& ctx, const ComputeCreateInfo& info) : m_ctx(&ctx) {
    ++pipelineAttempts;
    if (failure == Failure::Pipeline) throw std::runtime_error("injected pipeline failure");
    pipelinePaths.push_back(info.computeShaderPath);
    m_pipeline = ::handle<VkPipeline>(++nextHandle); CHECK(pipelines.insert(m_pipeline).second);
}
Pipeline::~Pipeline() { if (m_pipeline) CHECK(pipelines.erase(m_pipeline) == 1); }
}

void failureCases(mgfx::vk::Context& ctx, mgfx::TemporalDepthHistoryMode mode) {
    using namespace mgfx;
    for (Failure injected : {Failure::Pipeline, Failure::Image, Failure::Fallback}) {
        reset();
        {
            TAAPass pass(&ctx, mode);
            empty(pass);
            failure = injected; failAfter = 1;
            rejected([&] { pass.initialize(shape(2, 32, 24), 2); });
            REQUIRE(!pass.hasCommittedShaderArtifacts(), "failed full initialization must not commit TAA artifacts");
            empty(pass);
            if (injected == Failure::Pipeline) CHECK(pipelinePaths.empty() && imageAttempts == 0);
            else CHECK(pipelinePaths == std::vector<std::string>{expectedPath(mode)} && pipelines.size() == 1);
            if (injected == Failure::Fallback) {
                REQUIRE(fallbackAttempts == 1 && pass.targetShape().valid(), "fallback failure must follow committed target allocation");
                CHECK(!pass.zeroVelocityFallback());
            }
            failure = Failure::None;
            rejectedOneShot([&] { pass.initialize(shape(2, 32, 24), 2); });
            empty(pass);
            pass.cleanup(); empty(pass);
            rejectedOneShot([&] { pass.initialize(shape(2, 32, 24), 2); });
            empty(pass);
            if (injected != Failure::Pipeline) CHECK(pipelines.size() == 1);
        }
    }
    reset();
}

void successful(mgfx::vk::Context& ctx, mgfx::TemporalDepthHistoryMode mode,
                std::uint32_t frameCount, std::uint32_t viewCount) {
    using namespace mgfx;
    reset();
    {
        TAAPass pass(&ctx, mode);
        pass.prepare(); empty(pass);
        const auto original = shape(viewCount, 32, 24);
        const auto candidate = shape(viewCount, 28, 20);
        rejected([&] { pass.initialize(original, 0); });
        empty(pass);
        CHECK(pipelinePaths.empty() && images.empty() && imageAttempts == 0);
        pass.initialize(original, frameCount);
        CHECK(pass.zeroVelocityFallback() != VK_NULL_HANDLE && fallbackAttempts == 1);
        committed(pass, mode);
        const auto originalImages = images;
        const auto originalSamplers = samplers;
        const auto originalLayouts = layouts;
        const auto originalPools = pools;
        CHECK(originalSamplers.size() == 1 && originalLayouts.size() == 1 && originalPools.size() == 1);
        const auto originalFallback = pass.zeroVelocityFallback();
        rejectedOneShot([&] { pass.initialize(original, frameCount); });
        REQUIRE(images == originalImages && pass.zeroVelocityFallback() == originalFallback &&
                samplers == originalSamplers && layouts == originalLayouts && pools == originalPools,
                "rejected duplicate initialization preserves native handles");
        committed(pass, mode);
        CHECK(pass.prepareTargetsIfNeeded(candidate, frameCount));
        CHECK(pass.targetShape() == original); committed(pass, mode);
        pass.discardPreparedTargets(); committed(pass, mode);
        failure = Failure::Image; failAfter = 1;
        rejected([&] { (void)pass.prepareTargetsIfNeeded(candidate, frameCount); });
        failure = Failure::None;
        REQUIRE(pass.hasCommittedShaderArtifacts(), "failed TAA target must preserve report");
        CHECK(pass.targetShape() == original); committed(pass, mode);
        CHECK(pass.prepareTargetsIfNeeded(candidate, frameCount)); committed(pass, mode);
        pass.commitPreparedTargets(); CHECK(pass.targetShape() == candidate); committed(pass, mode);
        pass.cleanup(); empty(pass);
        rejectedOneShot([&] { pass.initialize(original, frameCount); });
        empty(pass);
        REQUIRE(pipelines.size() == 1, "TAA cleanup retains native pipeline while clearing report");
        pass.cleanup(); empty(pass);
    }
    reset();
}

#if defined(MGFX_ENABLE_DEPTH_TAA) && MGFX_ENABLE_DEPTH_TAA
void depthPreflightCorrection(mgfx::vk::Context& ctx) {
    using namespace mgfx;
    reset();
    {
        TAAPass pass(&ctx, TemporalDepthHistoryMode::PackedMotion);
        bool formatRejected = false;
        try { pass.initialize(shape(2, 4097, 24), 2); }
        catch (const std::runtime_error& e) {
            formatRejected = std::string(e.what()).find("sampled and storage R32F history") != std::string::npos;
        }
        REQUIRE(formatRejected, "depth format extent preflight must reject oversized shape");
        REQUIRE(samplerCreates == 0 && layoutCreates == 0 && poolCreates == 0 &&
                pipelineAttempts == 0 && imageAttempts == 0,
                "depth format preflight must not begin native creation");
        empty(pass);
        pass.initialize(shape(2, 32, 24), 2);
        committed(pass, TemporalDepthHistoryMode::PackedMotion);
    }
    reset();
}
#endif

int main() {
    using namespace mgfx;
    vk::Context ctx;
    ctx.dev.props.memoryTypeCount = 1;
    ctx.dev.props.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    auto& limits = ctx.dev.physicalProps.limits;
    limits.maxBoundDescriptorSets = 8;
    limits.maxPerStageDescriptorSamplers = limits.maxPerStageDescriptorSampledImages = 16;
    limits.maxDescriptorSetSamplers = limits.maxDescriptorSetSampledImages = 16;
    limits.maxPerStageDescriptorStorageImages = limits.maxDescriptorSetStorageImages = 8;
    limits.maxPerStageResources = 64;
    limits.maxComputeWorkGroupInvocations = 256;
    for (int i = 0; i < 3; ++i) { limits.maxComputeWorkGroupSize[i] = 256; limits.maxComputeWorkGroupCount[i] = 4096; }
    failureCases(ctx, TemporalDepthHistoryMode::Disabled);
    successful(ctx, TemporalDepthHistoryMode::Disabled, 1, 1);
    successful(ctx, TemporalDepthHistoryMode::Disabled, 3, 2);
#if defined(MGFX_ENABLE_DEPTH_TAA) && MGFX_ENABLE_DEPTH_TAA
    depthPreflightCorrection(ctx);
    for (const auto mode : {TemporalDepthHistoryMode::PackedMotion, TemporalDepthHistoryMode::SeparateExpectedDepth}) {
        failureCases(ctx, mode);
        successful(ctx, mode, 2, 2);
    }
#endif
    std::puts("TAA artifact owner checks passed");
}
