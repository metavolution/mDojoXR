// Exercise the real fog owner against tracked, device-free Vulkan link doubles.
#include "VolumetricFogPass.h"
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
template<class T> T handle(std::uintptr_t n) { return reinterpret_cast<T>(n); }
std::uintptr_t nextHandle = 100;
std::set<VkSampler> samplers;
std::set<VkImage> images;
std::set<VkImageView> views;
std::set<VkDeviceMemory> memories;
std::set<VkDescriptorSetLayout> layouts;
std::set<VkDescriptorPool> pools;
std::set<VkDescriptorSet> sets;
std::set<VkPipeline> pipelines;
std::vector<std::string> paths;
int allocations = 0, attempts = 0, failAttempt = 0;
const auto viewLayout = handle<VkDescriptorSetLayout>(5);
std::string expectedInject, expectedAccum;

template<class T> T acquire(std::set<T>& objects) {
    ++allocations; T h = handle<T>(++nextHandle); CHECK(objects.insert(h).second); return h;
}
template<class T> void release(std::set<T>& objects, T h) { CHECK(h && objects.erase(h) == 1); }
template<class F> void rejected(F&& f) {
    bool threw = false; try { f(); } catch (const std::exception&) { threw = true; }
    REQUIRE(threw, "expected initialization rejection");
}
void clean() {
    REQUIRE(samplers.empty() && images.empty() && views.empty() && memories.empty() &&
            layouts.empty() && pools.empty() && sets.empty() && pipelines.empty(),
            "destruction must release each acquired native resource");
}
void reset() { clean(); allocations = attempts = failAttempt = 0; paths.clear(); }
void uncommitted(const mgfx::VolumetricFogPass& pass) {
    const auto report = pass.shaderArtifacts();
    REQUIRE(!pass.hasCommittedShaderArtifacts() && report.pipelineCount == 0 && report.paths.empty(),
            "unfinished fog must not expose a partial report");
    REQUIRE(!pass.ready(), "unfinished fog must not be ready");
}
void committed(const mgfx::VolumetricFogPass& pass) {
    auto report = pass.shaderArtifacts();
    REQUIRE(pass.hasCommittedShaderArtifacts() && report.pipelineCount == 2,
            "committed fog pipeline count");
    auto expected = std::vector<std::string>{expectedInject, expectedAccum};
    std::sort(expected.begin(), expected.end());
    expected.erase(std::unique(expected.begin(), expected.end()), expected.end());
    REQUIRE(report.paths == expected, "committed fog paths");
    auto actual = paths; std::sort(actual.begin(), actual.end());
    actual.erase(std::unique(actual.begin(), actual.end()), actual.end());
    REQUIRE(report.paths == actual, "fog report must use actual ComputeCreateInfo paths");
    report.pipelineCount = 9; report.paths.clear();
    REQUIRE(pass.shaderArtifacts().pipelineCount == 2 && pass.shaderArtifacts().paths == expected,
            "fog report must be an independent snapshot");
}
}

namespace mgfx::vk {
[[noreturn]] void throwVk(const char*, VkResult result, const char*, int) { throw VulkanError("native failure", result); }
Pipeline::Pipeline(Context& ctx, const ComputeCreateInfo& info) : m_ctx(&ctx) {
    ++attempts; paths.push_back(info.computeShaderPath);
    CHECK(info.setLayouts.size() == 2 && info.setLayouts[0] == viewLayout && layouts.contains(info.setLayouts[1]));
    if (attempts == failAttempt) throw std::runtime_error("injected pipeline failure");
    m_pipeline = acquire(pipelines); m_pipelineLayout = ::handle<VkPipelineLayout>(++nextHandle);
}
Pipeline::~Pipeline() { release(pipelines, m_pipeline); }
}
extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSampler(VkDevice, const VkSamplerCreateInfo*, const VkAllocationCallbacks*, VkSampler* out) { *out = acquire(samplers); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroySampler(VkDevice, VkSampler h, const VkAllocationCallbacks*) { release(samplers, h); }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice, const VkImageCreateInfo* info, const VkAllocationCallbacks*, VkImage* out) { CHECK(info->imageType == VK_IMAGE_TYPE_3D); *out = acquire(images); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice, VkImage h, const VkAllocationCallbacks*) { release(images, h); }
VKAPI_ATTR void VKAPI_CALL vkGetImageMemoryRequirements(VkDevice, VkImage h, VkMemoryRequirements* out) { CHECK(images.contains(h)); *out = {64, 1, 1}; }
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks*, VkDeviceMemory* out) { CHECK(info->memoryTypeIndex == 0); *out = acquire(memories); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice, VkDeviceMemory h, const VkAllocationCallbacks*) { release(memories, h); }
VKAPI_ATTR VkResult VKAPI_CALL vkBindImageMemory(VkDevice, VkImage image, VkDeviceMemory memory, VkDeviceSize) { CHECK(images.contains(image) && memories.contains(memory)); return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice, const VkImageViewCreateInfo* info, const VkAllocationCallbacks*, VkImageView* out) { CHECK(images.contains(info->image)); *out = acquire(views); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice, VkImageView h, const VkAllocationCallbacks*) { release(views, h); }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo* info, const VkAllocationCallbacks*, VkDescriptorSetLayout* out) { CHECK(info->bindingCount == 2); *out = acquire(layouts); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout h, const VkAllocationCallbacks*) { release(layouts, h); }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorPool(VkDevice, const VkDescriptorPoolCreateInfo* info, const VkAllocationCallbacks*, VkDescriptorPool* out) { CHECK(info->poolSizeCount == 1 && info->pPoolSizes[0].descriptorCount == info->maxSets * 2); *out = acquire(pools); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorPool(VkDevice, VkDescriptorPool h, const VkAllocationCallbacks*) { release(pools, h); sets.clear(); }
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateDescriptorSets(VkDevice, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* out) { CHECK(pools.contains(info->descriptorPool)); for (std::uint32_t i = 0; i < info->descriptorSetCount; ++i) { CHECK(layouts.contains(info->pSetLayouts[i])); out[i] = acquire(sets); } return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, std::uint32_t count, const VkWriteDescriptorSet* writes, std::uint32_t, const VkCopyDescriptorSet*) { CHECK(count == 2 && sets.contains(writes[0].dstSet) && writes[0].dstSet == writes[1].dstSet); CHECK(views.contains(writes[0].pImageInfo->imageView) && views.contains(writes[1].pImageInfo->imageView)); }
}

int main(int argc, char** argv) {
    CHECK(argc == 3); expectedInject = argv[1]; expectedAccum = argv[2];
    mgfx::vk::Context ctx;
    ctx.dev.props.memoryTypeCount = 1;
    ctx.dev.props.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    reset(); rejected([] { mgfx::VolumetricFogPass pass(nullptr); });
    {
        mgfx::VolumetricFogPass pass(&ctx); uncommitted(pass);
        rejected([&] { pass.initialize(VK_NULL_HANDLE, 1); }); uncommitted(pass);
        rejected([&] { pass.initialize(viewLayout, 0); }); uncommitted(pass);
        rejected([&] { pass.initialize(viewLayout, ~0u); }); uncommitted(pass);
        REQUIRE(allocations == 0 && attempts == 0, "preflight must precede native allocations");
    }
    clean();
    for (int failed : {1, 2}) {
        reset(); failAttempt = failed;
        {
            mgfx::VolumetricFogPass pass(&ctx);
            rejected([&] { pass.initialize(viewLayout, 2); });
            REQUIRE(attempts == failed, "pipeline failure must stop at its boundary");
            uncommitted(pass);
            REQUIRE(pipelines.size() == static_cast<std::size_t>(failed - 1), "only completed pipelines are owned");
        }
        clean();
    }
    for (std::uint32_t frames : {1u, 3u}) {
        reset();
        {
            mgfx::VolumetricFogPass pass(&ctx); pass.initialize(viewLayout, frames); committed(pass);
            REQUIRE(attempts == 2 && pipelines.size() == 2, "fog creates exactly two native pipelines");
            for (std::uint32_t frame = 0; frame < frames; ++frame)
                for (std::uint32_t view = 0; view < mgfx::PresentationResourceKey::kMaxViews; ++view)
                    REQUIRE(pass.ready({frame, view}), "success must make each lane ready");
            REQUIRE(!pass.ready({frames, 0}) && !pass.ready({0, mgfx::PresentationResourceKey::kMaxViews}), "out of range lanes must not be ready");
            const int before = allocations;
            rejected([&] { pass.initialize(viewLayout, 1); });
            REQUIRE(allocations == before && attempts == 2 && pipelines.size() == 2,
                    "repeat initialization must preserve native resources");
            committed(pass); REQUIRE(pass.ready(), "repeat rejection must preserve readiness");
        }
        clean();
    }
    std::puts("Fog artifact owner checks passed");
}
