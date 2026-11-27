// Actual CullingPass ownership with device-free pipeline and allocator doubles.
#include "CullingPass.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/ShaderReflect.h"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "check failed line %d: %s\n", __LINE__, #x); std::abort(); } } while (false)

namespace {
template<class T> T handle(std::uintptr_t id) { return reinterpret_cast<T>(id); }
std::uintptr_t nextHandle = 10;
VkDescriptorSetLayout liveLayout = VK_NULL_HANDLE;
std::map<VkDescriptorSet, VkDescriptorSetLayout> liveSets;
unsigned pipelineCount = 0, freed = 0;
int allocationsBeforeFailure = -1;
bool failReflection = false, failLayout = false, failPipeline = false;
std::string reflectedPath, pipelinePath;

template<class F> void rejected(F&& f) {
    bool threw = false;
    try { f(); } catch (const std::exception&) { threw = true; }
    CHECK(threw);
}
void emptyReport(const mgfx::CullingPass& pass) {
    const auto report = pass.shaderArtifacts();
    CHECK(report.pipelineCount == 0 && report.paths.empty());
}
}

extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorSetLayout(
        VkDevice, const VkDescriptorSetLayoutCreateInfo* info,
        const VkAllocationCallbacks*, VkDescriptorSetLayout* out) {
    CHECK(liveLayout == VK_NULL_HANDLE && info->bindingCount == 5);
    if (failLayout) {
        *out = handle<VkDescriptorSetLayout>(++nextHandle); // Failed output is not owned.
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    liveLayout = *out = handle<VkDescriptorSetLayout>(++nextHandle);
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(
        VkDevice, VkDescriptorSetLayout layout, const VkAllocationCallbacks*) {
    CHECK(layout == liveLayout && pipelineCount == 0);
    for (const auto& [set, owner] : liveSets) { (void)set; CHECK(owner != layout); }
    liveLayout = VK_NULL_HANDLE;
}
}

namespace mgfx::vk {
DescriptorAllocator::DescriptorAllocator(Context& ctx, std::uint32_t,
                                         const std::vector<VkDescriptorPoolSize>&)
    : m_ctx(&ctx) {}
DescriptorAllocator::~DescriptorAllocator() = default;
VkDescriptorSet DescriptorAllocator::allocate(VkDescriptorSetLayout layout) {
    if (allocationsBeforeFailure == 0) throw std::runtime_error("injected set failure");
    if (allocationsBeforeFailure > 0) --allocationsBeforeFailure;
    auto set = ::handle<VkDescriptorSet>(++nextHandle);
    CHECK(liveSets.emplace(set, layout).second);
    return set;
}
void DescriptorAllocator::free(VkDescriptorSet set) noexcept {
    const auto it = liveSets.find(set);
    CHECK(it != liveSets.end());
    if (it->second != ::handle<VkDescriptorSetLayout>(1)) CHECK(it->second == liveLayout);
    liveSets.erase(it);
    ++freed;
}
std::vector<VkDescriptorSetLayoutBinding> reflectSetBindingsFromFile(
        const std::string& path, std::uint32_t set, VkShaderStageFlags stage) {
    reflectedPath = path;
    CHECK(set == 0 && stage == VK_SHADER_STAGE_COMPUTE_BIT);
    if (failReflection) throw std::runtime_error("injected reflection failure");
    std::vector<VkDescriptorSetLayoutBinding> bindings(5);
    for (std::uint32_t i = 0; i < 5; ++i) {
        bindings[i].binding = i;
        bindings[i].descriptorType = i == 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                             : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags = stage;
    }
    return bindings;
}
Pipeline::Pipeline(Context& ctx, const ComputeCreateInfo& info) : m_ctx(&ctx) {
    pipelinePath = info.computeShaderPath;
    CHECK(info.setLayouts.size() == 1 && info.setLayouts[0] == liveLayout);
    if (failPipeline) throw std::runtime_error("injected pipeline failure");
    m_pipeline = ::handle<VkPipeline>(++nextHandle);
    ++pipelineCount;
}
Pipeline::~Pipeline() { if (m_pipeline) { CHECK(pipelineCount == 1); --pipelineCount; } }
}

int main() {
    using namespace mgfx;
    vk::Context ctx;
    ctx.dev.physicalProps.limits.maxPushConstantsSize = 1024;
    ctx.shaderDirectory = "fixture-root";
    vk::DescriptorAllocator allocator(ctx, 32, {});
    const auto unrelated = allocator.allocate(handle<VkDescriptorSetLayout>(1));
    {
        CullingPass pass(&ctx, &allocator);
        emptyReport(pass);
        rejected([&] { pass.prepare(0); });
        emptyReport(pass);

        failReflection = true;
        rejected([&] { pass.prepare(1); });
        failReflection = false;
        CHECK(liveLayout == VK_NULL_HANDLE && liveSets.size() == 1 && pipelineCount == 0);
        emptyReport(pass);

        failLayout = true;
        rejected([&] { pass.prepare(1); });
        failLayout = false;
        CHECK(liveLayout == VK_NULL_HANDLE && liveSets.size() == 1 && pipelineCount == 0);
        emptyReport(pass);

        failPipeline = true;
        rejected([&] { pass.prepare(1); });
        failPipeline = false;
        CHECK(liveLayout == VK_NULL_HANDLE && liveSets.size() == 1 && pipelineCount == 0);
        emptyReport(pass);

        const auto freedBefore = freed;
        allocationsBeforeFailure = 2;
        rejected([&] { pass.prepare(1); });
        allocationsBeforeFailure = -1;
        CHECK(freed == freedBefore + 2 && liveLayout == VK_NULL_HANDLE &&
              liveSets.size() == 1 && liveSets.contains(unrelated) && pipelineCount == 0);
        emptyReport(pass);

        pass.prepare(1);
        const auto report = pass.shaderArtifacts();
        CHECK(report.pipelineCount == 1 && report.paths == std::vector<std::string>{pipelinePath});
        CHECK(pipelinePath == "shaders/culling.comp.spv" &&
              reflectedPath == ctx.resolveShaderPath(pipelinePath).string());
        CHECK(liveSets.size() == 7 && liveSets.contains(unrelated) && pipelineCount == 1);
        rejected([&] { pass.prepare(1); });
        CHECK(pass.shaderArtifacts().paths == report.paths && liveSets.size() == 7 && pipelineCount == 1);
        pass.cleanup();
        pass.cleanup();
        emptyReport(pass);
        CHECK(freed == freedBefore + 8 && liveLayout == VK_NULL_HANDLE &&
              liveSets.size() == 1 && liveSets.contains(unrelated) && pipelineCount == 0);
    }
    CHECK(liveSets.size() == 1 && liveSets.contains(unrelated));
    allocator.free(unrelated);
    CHECK(liveSets.empty());
}
