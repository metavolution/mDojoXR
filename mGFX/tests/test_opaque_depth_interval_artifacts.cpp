// Real interval owner and Descriptor implementation with device-free native sinks.
#include "OpaqueDepthIntervalPass.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Context.h"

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
enum class Failure { None, Sampler, SetLayout, Pool, Sets, Pipeline };
Failure failure = Failure::None;
VkSampler sampler{};
VkDescriptorSetLayout setLayout{};
VkDescriptorPool pool{};
VkPipeline pipeline{};
std::set<VkDescriptorSet> sets;
int nativeCalls = 0, writes = 0, dispatches = 0, pipelineAttempts = 0, setAllocations = 0;
std::vector<std::string> pipelinePaths;
std::string expectedPath;

template<class F> void rejected(F&& f) {
    bool threw = false; try { f(); } catch (const std::exception&) { threw = true; }
    CHECK(threw);
}
void clean() {
    REQUIRE(!sampler && !setLayout && !pool && !pipeline && sets.empty(),
            "all acquired native objects must be released exactly once");
}
void reset() {
    clean(); failure = Failure::None; nativeCalls = writes = dispatches = pipelineAttempts = setAllocations = 0;
    pipelinePaths.clear();
}
void committed(const mgfx::OpaqueDepthIntervalPass& pass) {
    auto report = pass.shaderArtifacts();
    REQUIRE(pass.hasCommittedShaderArtifacts() && report.pipelineCount == 1,
            "committed interval pipeline count");
    REQUIRE(report.paths == std::vector<std::string>{expectedPath}, "committed interval path");
    REQUIRE(pipelinePaths == report.paths, "report must use actual ComputeCreateInfo path");
    report.pipelineCount = 99; report.paths.clear();
    REQUIRE(pass.shaderArtifacts().pipelineCount == 1 && pass.shaderArtifacts().paths == pipelinePaths,
            "report must be an independent copy");
}
}

namespace mgfx::vk {
[[noreturn]] void throwVk(const char*, VkResult result, const char*, int) { throw VulkanError("injected native failure", result); }
Pipeline::Pipeline(Context& ctx, const ComputeCreateInfo& info) : m_ctx(&ctx) {
    ++pipelineAttempts; pipelinePaths.push_back(info.computeShaderPath);
    CHECK(info.setLayouts.size() == 1 && info.setLayouts[0] == setLayout && info.pushConstantSize == 0);
    if (failure == Failure::Pipeline) throw std::runtime_error("injected pipeline failure");
    CHECK(!pipeline); pipeline = m_pipeline = ::handle<VkPipeline>(++nextHandle);
    m_pipelineLayout = ::handle<VkPipelineLayout>(++nextHandle);
}
Pipeline::~Pipeline() { CHECK(m_pipeline && m_pipeline == pipeline); pipeline = {}; }
}
extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSampler(VkDevice, const VkSamplerCreateInfo*, const VkAllocationCallbacks*, VkSampler* out) {
    ++nativeCalls; CHECK(!sampler); if (failure == Failure::Sampler) return VK_ERROR_DEVICE_LOST;
    sampler = *out = handle<VkSampler>(++nextHandle); return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroySampler(VkDevice, VkSampler h, const VkAllocationCallbacks*) { CHECK(h && h == sampler && !pool && !setLayout); sampler = {}; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo* info, const VkAllocationCallbacks*, VkDescriptorSetLayout* out) {
    ++nativeCalls; CHECK(!setLayout && info->bindingCount == 2); if (failure == Failure::SetLayout) return VK_ERROR_DEVICE_LOST;
    setLayout = *out = handle<VkDescriptorSetLayout>(++nextHandle); return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout h, const VkAllocationCallbacks*) { CHECK(h && h == setLayout && !pool); setLayout = {}; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorPool(VkDevice, const VkDescriptorPoolCreateInfo* info, const VkAllocationCallbacks*, VkDescriptorPool* out) {
    ++nativeCalls; CHECK(!pool && info->maxSets > 0 && info->poolSizeCount == 2); if (failure == Failure::Pool) return VK_ERROR_DEVICE_LOST;
    pool = *out = handle<VkDescriptorPool>(++nextHandle); return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorPool(VkDevice, VkDescriptorPool h, const VkAllocationCallbacks*) { CHECK(h && h == pool && !pipeline); pool = {}; sets.clear(); }
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateDescriptorSets(VkDevice, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* out) {
    ++nativeCalls; ++setAllocations; CHECK(info->descriptorPool == pool); if (failure == Failure::Sets) return VK_ERROR_DEVICE_LOST;
    for (std::uint32_t i = 0; i < info->descriptorSetCount; ++i) { CHECK(info->pSetLayouts[i] == setLayout); out[i] = handle<VkDescriptorSet>(++nextHandle); CHECK(sets.insert(out[i]).second); }
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, std::uint32_t count, const VkWriteDescriptorSet* desc, std::uint32_t, const VkCopyDescriptorSet*) {
    ++writes; CHECK(count == 2 && sets.contains(desc[0].dstSet) && desc[0].dstSet == desc[1].dstSet);
    CHECK(desc[0].pImageInfo->sampler == sampler && desc[1].pImageInfo->sampler == VK_NULL_HANDLE);
}
VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint point, VkPipeline h) { CHECK(point == VK_PIPELINE_BIND_POINT_COMPUTE && h == pipeline); }
VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout h, std::uint32_t, std::uint32_t count, const VkDescriptorSet* s, std::uint32_t, const std::uint32_t*) { CHECK(h && count == 1 && sets.contains(*s)); }
VKAPI_ATTR void VKAPI_CALL vkCmdDispatch(VkCommandBuffer, std::uint32_t x, std::uint32_t y, std::uint32_t z) { CHECK(x == 3 && y == 2 && z == 1); ++dispatches; }
}

int main(int argc, char** argv) {
    CHECK(argc == 2); expectedPath = argv[1];
    mgfx::vk::Context ctx;
    auto& limits = ctx.dev.physicalProps.limits;
    limits.maxComputeWorkGroupSize[0] = limits.maxComputeWorkGroupSize[1] = 8;
    limits.maxComputeWorkGroupInvocations = 64; limits.maxImageDimension2D = 4096;
    limits.maxComputeWorkGroupCount[0] = limits.maxComputeWorkGroupCount[1] = 4096;
    reset();
    rejected([&] { mgfx::OpaqueDepthIntervalPass p(ctx, 0); });
    limits.maxComputeWorkGroupSize[0] = 7; rejected([&] { mgfx::OpaqueDepthIntervalPass p(ctx, 1); }); limits.maxComputeWorkGroupSize[0] = 8;
    limits.maxComputeWorkGroupSize[1] = 7; rejected([&] { mgfx::OpaqueDepthIntervalPass p(ctx, 1); }); limits.maxComputeWorkGroupSize[1] = 8;
    limits.maxComputeWorkGroupInvocations = 63; rejected([&] { mgfx::OpaqueDepthIntervalPass p(ctx, 1); }); limits.maxComputeWorkGroupInvocations = 64;
    rejected([&] { mgfx::OpaqueDepthIntervalPass p(ctx, ~0u); });
    REQUIRE(nativeCalls == 0 && pipelineAttempts == 0, "preflight must precede native work"); clean();
    struct FailureCase { Failure where; int calls; int pipelineAttempts; int allocations; };
    for (const auto test : {FailureCase{Failure::Sampler, 1, 0, 0},
                            FailureCase{Failure::SetLayout, 2, 0, 0},
                            FailureCase{Failure::Pool, 3, 0, 0},
                            FailureCase{Failure::Sets, 4, 0, 1},
                            FailureCase{Failure::Pipeline, 4, 1, 1}}) {
        reset(); failure = test.where;
        rejected([&] { mgfx::OpaqueDepthIntervalPass p(ctx, 2); });
        REQUIRE(nativeCalls == test.calls && pipelineAttempts == test.pipelineAttempts &&
                setAllocations == test.allocations, "failure must stop at its acquisition boundary");
        clean();
    }
    for (const std::uint32_t frames : {1u, 3u}) {
        reset();
        {
            mgfx::OpaqueDepthIntervalPass pass(ctx, frames);
            committed(pass);
            CHECK(sets.size() == frames * mgfx::PresentationResourceKey::kMaxViews && setAllocations == 1 && pipelineAttempts == 1);
            mgfx::OpaqueDepthIntervalPass::Input input{};
            input.rasterImage = handle<VkImage>(1); input.rasterView = handle<VkImageView>(2);
            input.intervalImage = handle<VkImage>(3); input.intervalView = handle<VkImageView>(4);
            input.extent = {17, 9}; input.generation = 1;
            for (std::uint32_t frame = 0; frame < frames; ++frame) {
                pass.beginFrame(frame); committed(pass);
                for (std::uint32_t view = 0; view < mgfx::PresentationResourceKey::kMaxViews; ++view) {
                    const mgfx::PresentationResourceKey key{frame, view};
                    pass.prepareDispatch(key, input); committed(pass);
                    rejected([&] { pass.prepareDispatch(key, input); });
                    pass.execute(handle<VkCommandBuffer>(1), key); committed(pass);
                }
            }
            const auto expectedWrites = static_cast<int>(frames * mgfx::PresentationResourceKey::kMaxViews);
            CHECK(writes == expectedWrites && dispatches == expectedWrites);
            // beginFrame is the caller's retired-slot boundary, not a GPU wait.
            pass.beginFrame(0);
            pass.prepareDispatch({0, 0}, input); pass.execute(handle<VkCommandBuffer>(1), {0, 0});
            CHECK(writes == expectedWrites && pipelineAttempts == 1 && setAllocations == 1);
            pass.beginFrame(0); ++input.generation; pass.prepareDispatch({0, 0}, input);
            CHECK(writes == expectedWrites + 1); committed(pass);
        }
        clean();
    }
    std::puts("Opaque depth interval artifact owner checks passed");
}
