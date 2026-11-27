// Real BloomPass lifecycle with device-free Vulkan and pipeline sinks.
#include "BloomPass.h"
#include "mgfx/vk/Common.h"

#include <algorithm>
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
std::uintptr_t nextHandle = 50;
enum class Failure { None, Pipeline, Descriptor, Image };
Failure failure = Failure::None;
int failAfter = 0;
bool inject(Failure kind) { return failure == kind && failAfter-- == 0; }
std::set<VkPipeline> pipelines;
std::set<VkImage> images;
std::set<VkDeviceMemory> memories;
std::set<VkImageView> views;
std::vector<std::pair<std::string, std::string>> pipelinePaths;
int descriptorAllocations = 0;
using mgfx::CommittedShaderArtifacts;
void empty(const mgfx::BloomPass& pass) {
    auto report = pass.shaderArtifacts();
    REQUIRE(!pass.hasCommittedShaderArtifacts() && report.pipelineCount == 0 && report.paths.empty(),
            "uncommitted Bloom must report no artifacts");
}
void committed(const mgfx::BloomPass& pass) {
    auto report = pass.shaderArtifacts();
#if defined(__ANDROID__)
    const std::vector<std::string> expected{"shaders/mobile/bloom_quest.frag.spv", "shaders/post.vert.spv"};
#else
    const std::vector<std::string> expected{"shaders/bloom.frag.spv", "shaders/post.vert.spv"};
#endif
    REQUIRE(pass.hasCommittedShaderArtifacts() && report.pipelineCount == 2 && report.paths == expected,
            "committed Bloom paths and pipeline count");
    REQUIRE(pipelines.size() == 2, "committed Bloom must retain both pipeline slots");
    CHECK(pipelinePaths.size() == 2);
    for (const auto& [vertex, fragment] : pipelinePaths) {
        REQUIRE(vertex == expected[1] && fragment == expected[0], "report must match native pipeline paths");
    }
    report.paths.clear(); report.pipelineCount = 0;
    REQUIRE(pass.shaderArtifacts().pipelineCount == 2 && pass.shaderArtifacts().paths == expected,
            "Bloom artifact copy must be independent");
}
template<class F> void rejected(F&& f) {
    bool threw = false;
    try { f(); } catch (const std::exception&) { threw = true; }
    CHECK(threw);
}
void reset() {
    CHECK(pipelines.empty() && images.empty() && memories.empty() && views.empty());
    failure = Failure::None; pipelinePaths.clear(); descriptorAllocations = 0;
}
std::vector<VkImageView> sources() {
    return {handle<VkImageView>(11), handle<VkImageView>(12), handle<VkImageView>(13), handle<VkImageView>(14)};
}
mgfx::SceneTargetShape shape(std::uint32_t width, std::uint32_t height) {
    mgfx::SceneTargetShape s{}; s.viewCount = 2;
    for (auto& e : s.viewExtents) e = {width, height};
    return s;
}
}

extern "C" {
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice, VkFormat, VkFormatProperties* out) { *out = {}; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSampler(VkDevice, const VkSamplerCreateInfo*, const VkAllocationCallbacks*, VkSampler* out) { *out = handle<VkSampler>(++nextHandle); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroySampler(VkDevice, VkSampler, const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout, const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL vkDestroyPipelineLayout(VkDevice, VkPipelineLayout, const VkAllocationCallbacks*) {}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice, const VkImageCreateInfo*, const VkAllocationCallbacks*, VkImage* out) {
    if (inject(Failure::Image)) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    *out = handle<VkImage>(++nextHandle); CHECK(images.insert(*out).second); return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice, VkImage image, const VkAllocationCallbacks*) { CHECK(images.erase(image) == 1); }
VKAPI_ATTR void VKAPI_CALL vkGetImageMemoryRequirements(VkDevice, VkImage, VkMemoryRequirements* out) { *out = {}; out->size = 64; out->memoryTypeBits = 1; }
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice, const VkMemoryAllocateInfo*, const VkAllocationCallbacks*, VkDeviceMemory* out) { *out = handle<VkDeviceMemory>(++nextHandle); CHECK(memories.insert(*out).second); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice, VkDeviceMemory memory, const VkAllocationCallbacks*) { CHECK(memories.erase(memory) == 1); }
VKAPI_ATTR VkResult VKAPI_CALL vkBindImageMemory(VkDevice, VkImage, VkDeviceMemory, VkDeviceSize) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice, const VkImageViewCreateInfo*, const VkAllocationCallbacks*, VkImageView* out) { *out = handle<VkImageView>(++nextHandle); CHECK(views.insert(*out).second); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice, VkImageView view, const VkAllocationCallbacks*) { CHECK(views.erase(view) == 1); }
VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, std::uint32_t, const VkWriteDescriptorSet*, std::uint32_t, const VkCopyDescriptorSet*) {}
}

namespace mgfx::vk {
VertexInputDescription vertexInputDescription() { return {}; }
[[noreturn]] void throwVk(const char*, VkResult result, const char*, int) { throw VulkanError("injected Vulkan failure", result); }
DescriptorSetLayoutBuilder& DescriptorSetLayoutBuilder::addBinding(std::uint32_t, VkDescriptorType, VkShaderStageFlags, std::uint32_t) { return *this; }
VkDescriptorSetLayout DescriptorSetLayoutBuilder::build(VkDevice) const { return ::handle<VkDescriptorSetLayout>(++nextHandle); }
DescriptorAllocator::DescriptorAllocator(Context& ctx, std::uint32_t, const std::vector<VkDescriptorPoolSize>&) : m_ctx(&ctx) {}
DescriptorAllocator::~DescriptorAllocator() = default;
VkDescriptorSet DescriptorAllocator::allocate(VkDescriptorSetLayout) {
    if (inject(Failure::Descriptor)) throw std::runtime_error("injected descriptor failure");
    ++descriptorAllocations; return ::handle<VkDescriptorSet>(++nextHandle);
}
VkPipelineLayout createPipelineLayout(VkDevice, std::span<const VkDescriptorSetLayout>, std::uint32_t, VkShaderStageFlags) { return ::handle<VkPipelineLayout>(++nextHandle); }
Pipeline::Pipeline(Context& ctx, const CreateInfo& info) : m_ctx(&ctx) {
    if (inject(Failure::Pipeline)) throw std::runtime_error("injected pipeline failure");
    pipelinePaths.emplace_back(info.vertexShaderPath, info.fragmentShaderPath);
    m_pipeline = ::handle<VkPipeline>(++nextHandle); CHECK(pipelines.insert(m_pipeline).second);
}
Pipeline::~Pipeline() { if (m_pipeline) CHECK(pipelines.erase(m_pipeline) == 1); }
}

int main() {
    using namespace mgfx;
    vk::Context ctx;
    ctx.dev.props.memoryTypeCount = 1;
    ctx.dev.props.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    vk::DescriptorAllocator allocator(ctx, 256, {});
    const auto src = sources();
    const auto originalShape = shape(32, 24);
    for (const auto [kind, after] : std::vector<std::pair<Failure, int>>{
             {Failure::Pipeline, 0}, {Failure::Pipeline, 1}, {Failure::Descriptor, 2}}) {
        reset();
        {
            BloomPass pass(&ctx, &allocator, {});
            empty(pass);
            std::vector<VkDescriptorSet> post;
            failure = kind; failAfter = after;
            rejected([&] { pass.initialize(originalShape, src, post); });
            REQUIRE(!pass.hasCommittedShaderArtifacts(), "initial pipeline or descriptor failure must not commit");
            empty(pass);
            failure = Failure::None;
            pass.ensureRuntimeResources(src, originalShape.extent(0));
            committed(pass); // Stable resources can commit before targets exist.
            pass.cleanup(); empty(pass); pass.cleanup(); empty(pass);
        }
    }
    reset();
    {
        BloomPass pass(&ctx, &allocator, {});
        std::vector<VkDescriptorSet> post;
        pass.prepare(); empty(pass);
        pass.initialize(originalShape, src, post);
        committed(pass);
        const auto allocations = descriptorAllocations;
        pass.ensureRuntimeResources(src, originalShape.extent(0));
        committed(pass);
        CHECK(descriptorAllocations == allocations && pipelinePaths.size() == 2);
        auto invalid = src; invalid[0] = VK_NULL_HANDLE;
        rejected([&] { pass.ensureRuntimeResources(invalid, originalShape.extent(0)); });
        committed(pass);
        const auto candidate = shape(28, 20);
        CHECK(pass.prepareTargetsIfNeeded(candidate)); committed(pass);
        pass.discardPreparedTargets(); committed(pass);
        failure = Failure::Image; failAfter = 1;
        rejected([&] { (void)pass.prepareTargetsIfNeeded(candidate); });
        failure = Failure::None;
        REQUIRE(pass.hasCommittedShaderArtifacts(), "failed target candidate must preserve report");
        committed(pass);
        CHECK(pass.prepareTargetsIfNeeded(candidate)); committed(pass);
        pass.commitPreparedTargets(); committed(pass);
        CHECK(pass.targetShape() == candidate);
        pass.cleanup(); empty(pass); pass.cleanup(); empty(pass);
    }
    reset();
    {
        BloomPassConfig config{}; config.enabled = false;
        BloomPass pass(&ctx, &allocator, config);
        std::vector<VkDescriptorSet> post;
        pass.initialize(originalShape, src, post);
        empty(pass);
        CHECK(pipelinePaths.empty() && descriptorAllocations == 0);
        pass.cleanup(); empty(pass);
    }
    reset();
    std::puts("Bloom artifact owner checks passed");
}
