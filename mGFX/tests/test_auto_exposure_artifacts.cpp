// Actual AutoExposurePass lifecycle with device-free lower-level doubles.
#include "AutoExposurePass.h"
#include "mgfx/vk/Common.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#define REQUIRE(x, message) do { if (!(x)) { std::fprintf(stderr, "%s (line %d): %s\n", message, __LINE__, #x); std::exit(1); } } while (false)
#define CHECK(x) REQUIRE(x, "fixture check failed")

namespace {
template<class T> T handle(std::uintptr_t n) { return reinterpret_cast<T>(n); }
std::uintptr_t nextHandle = 10;
enum class Failure { None, Sampler, Pipeline, Buffer, Descriptor };
Failure failure = Failure::None;
int failAfter = 0;
std::set<VkPipeline> pipelines;
std::set<VkBuffer> buffers;
std::set<VkDescriptorSet> sets;
std::set<VkDescriptorSet> acquiredSets;
std::set<VkDescriptorSet> releasedSets;
int pipelineAttempts = 0, bufferAttempts = 0, descriptorAttempts = 0;
int uploads = 0, descriptorWrites = 0;
int layoutCreates = 0, layoutDestroys = 0, samplerCreates = 0, samplerDestroys = 0;
constexpr VkResult samplerError = VK_ERROR_DEVICE_LOST;
VkSampler poisonSampler() { return handle<VkSampler>(1); }
VkDescriptorSetLayout layout = VK_NULL_HANDLE;
VkSampler sampler = VK_NULL_HANDLE;
std::vector<std::string> pipelinePaths;
bool inject(Failure kind) {
    return failure == kind && failAfter-- == 0;
}
template<class F> void rejected(F&& f) {
    bool threw = false;
    try { f(); } catch (const std::exception&) { threw = true; }
    CHECK(threw);
}
void empty(const mgfx::AutoExposurePass& pass) {
    const auto report = pass.shaderArtifacts();
    CHECK(report.pipelineCount == 0 && report.paths.empty());
}
void resetObservations() {
    CHECK(pipelines.empty() && buffers.empty() && sets.empty());
    CHECK(layout == VK_NULL_HANDLE && sampler == VK_NULL_HANDLE);
    acquiredSets.clear(); releasedSets.clear(); pipelinePaths.clear();
    pipelineAttempts = bufferAttempts = descriptorAttempts = 0;
    uploads = descriptorWrites = 0;
    layoutCreates = layoutDestroys = samplerCreates = samplerDestroys = 0;
    failure = Failure::None;
}
void exactSets(std::size_t expected) {
    REQUIRE(acquiredSets.size() == expected, "descriptor acquisition cardinality");
    REQUIRE(releasedSets == acquiredSets, "descriptor exact-once release");
    REQUIRE(sets.empty(), "descriptor retained allocation");
}
void reclaimed() {
    CHECK(pipelines.empty() && buffers.empty() && sets.empty());
    CHECK(layout == VK_NULL_HANDLE && sampler == VK_NULL_HANDLE);
}
}

extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSampler(VkDevice, const VkSamplerCreateInfo*,
                                               const VkAllocationCallbacks*, VkSampler* out) {
    CHECK(sampler == VK_NULL_HANDLE && *out == VK_NULL_HANDLE);
    ++samplerCreates;
    if (failure == Failure::Sampler) {
        *out = poisonSampler();
        return samplerError;
    }
    sampler = *out = handle<VkSampler>(++nextHandle);
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroySampler(VkDevice, VkSampler value, const VkAllocationCallbacks*) {
    REQUIRE(value != poisonSampler(), "sampler failed output must never be destroyed");
    REQUIRE(sets.empty(), "descriptor release before sampler destruction");
    CHECK(value == sampler); ++samplerDestroys; sampler = VK_NULL_HANDLE;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout value,
                                                        const VkAllocationCallbacks*) {
    REQUIRE(sets.empty(), "descriptor release before layout destruction");
    CHECK(value == layout); ++layoutDestroys; layout = VK_NULL_HANDLE;
}
VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, std::uint32_t count,
                                                   const VkWriteDescriptorSet* writes,
                                                   std::uint32_t, const VkCopyDescriptorSet*) {
    ++descriptorWrites;
    CHECK(count == 2 && sets.contains(writes[0].dstSet) && writes[0].dstSet == writes[1].dstSet);
    CHECK(buffers.contains(writes[0].pBufferInfo->buffer));
    CHECK(buffers.contains(writes[1].pBufferInfo->buffer));
}
}

namespace mgfx::vk {
DescriptorSetLayoutBuilder& DescriptorSetLayoutBuilder::addBinding(std::uint32_t, VkDescriptorType,
                                                                    VkShaderStageFlags, std::uint32_t) {
    return *this;
}
VkDescriptorSetLayout DescriptorSetLayoutBuilder::build(VkDevice) const {
    CHECK(layout == VK_NULL_HANDLE);
    ++layoutCreates;
    return layout = ::handle<VkDescriptorSetLayout>(++nextHandle);
}
DescriptorAllocator::DescriptorAllocator(Context& ctx, std::uint32_t, const std::vector<VkDescriptorPoolSize>&)
    : m_ctx(&ctx) {}
DescriptorAllocator::~DescriptorAllocator() = default;
VkDescriptorSet DescriptorAllocator::allocate(VkDescriptorSetLayout owner) {
    CHECK(owner == layout);
    ++descriptorAttempts;
    if (inject(Failure::Descriptor)) throw std::runtime_error("injected descriptor failure");
    const auto set = ::handle<VkDescriptorSet>(++nextHandle);
    CHECK(sets.insert(set).second && acquiredSets.insert(set).second);
    return set;
}
void DescriptorAllocator::free(VkDescriptorSet set) noexcept {
    if (set) CHECK(sets.erase(set) == 1 && releasedSets.insert(set).second);
}
Pipeline::Pipeline(Context& ctx, const ComputeCreateInfo& info) : m_ctx(&ctx) {
    CHECK(info.setLayouts.size() == 1 && info.setLayouts[0] == ::layout);
    ++pipelineAttempts;
    pipelinePaths.push_back(info.computeShaderPath);
    if (inject(Failure::Pipeline)) throw std::runtime_error("injected pipeline failure");
    m_pipeline = ::handle<VkPipeline>(++nextHandle);
    CHECK(pipelines.insert(m_pipeline).second);
}
Pipeline::~Pipeline() {
    REQUIRE(sets.empty(), "descriptor release before pipeline destruction");
    if (m_pipeline) CHECK(pipelines.erase(m_pipeline) == 1);
}
Buffer::Buffer(Context& ctx, VkDeviceSize size, VkBufferUsageFlags usage, BufferLocation location, bool)
    : m_ctx(&ctx), m_size(size), m_usage(usage), m_location(location) {
    ++bufferAttempts;
    if (inject(Failure::Buffer)) throw std::runtime_error("injected buffer failure");
    m_buffer = ::handle<VkBuffer>(++nextHandle);
    CHECK(buffers.insert(m_buffer).second);
}
Buffer::~Buffer() {
    REQUIRE(sets.empty(), "descriptor release before buffer destruction");
    if (m_buffer) CHECK(buffers.erase(m_buffer) == 1);
}
void Buffer::uploadStaged(const void*, VkDeviceSize size, VkDeviceSize offset) {
    ++uploads;
    CHECK(size <= m_size && offset == 0);
}
}

void samplerFailure(mgfx::vk::Context& ctx, mgfx::vk::DescriptorAllocator& allocator, bool explicitCleanup) {
    using namespace mgfx;
    resetObservations();
    {
        AutoExposurePass pass(&ctx, &allocator, 2);
        failure = Failure::Sampler;
        bool caught = false;
        try { pass.prepare(); }
        catch (const vk::VulkanError& e) {
            caught = true;
            REQUIRE(e.result() == samplerError, "sampler failure preserves VkResult");
        }
        REQUIRE(caught, "sampler failure must throw VulkanError");
        REQUIRE(!pass.prepared() && !pass.readbackAvailable(), "sampler failure must not publish readiness");
        empty(pass);
        REQUIRE(layoutCreates == 1 && layoutDestroys == 0 && layout != VK_NULL_HANDLE,
                "sampler failure retains partial layout ownership");
        REQUIRE(samplerCreates == 1 && samplerDestroys == 0 && sampler == VK_NULL_HANDLE,
                "sampler failure must not adopt output");
        REQUIRE(pipelineAttempts == 0 && bufferAttempts == 0 && descriptorAttempts == 0 &&
                uploads == 0 && descriptorWrites == 0,
                "sampler failure must stop later work");
        failure = Failure::None;
        bool oneShot = false;
        try { pass.prepare(); } catch (const std::logic_error&) { oneShot = true; }
        REQUIRE(oneShot, "sampler failure must remain one-shot");
        REQUIRE(pipelineAttempts == 0 && layoutCreates == 1, "rejected retry must not create work");
        if (explicitCleanup) {
            pass.cleanup();
            REQUIRE(layoutDestroys == 1 && samplerDestroys == 0, "sampler failure cleanup ownership");
            pass.cleanup();
            REQUIRE(layoutDestroys == 1 && samplerDestroys == 0, "sampler failure repeated cleanup");
        }
    }
    REQUIRE(layoutDestroys == 1 && samplerDestroys == 0, "sampler failure destructor ownership");
    exactSets(0);
    reclaimed();
}

void partialFailure(mgfx::vk::Context& ctx, mgfx::vk::DescriptorAllocator& allocator,
                    Failure kind, int after, bool explicitCleanup) {
    using namespace mgfx;
    resetObservations();
    {
        AutoExposurePass pass(&ctx, &allocator, 2);
        empty(pass);
        failure = kind; failAfter = after;
        rejected([&] { pass.prepare(); });
        empty(pass);
        CHECK(!pass.prepared());
        if (kind == Failure::Descriptor) {
            REQUIRE(descriptorAttempts == after + 1 && acquiredSets.size() == static_cast<std::size_t>(after),
                    "partial descriptor acquisition cardinality");
            REQUIRE(releasedSets.empty() && sets == acquiredSets, "partial descriptors stay owned until cleanup");
        }
        failure = Failure::None;
        rejected([&] { pass.prepare(); });
        empty(pass);
        if (explicitCleanup) {
            pass.cleanup();
            empty(pass);
            exactSets(kind == Failure::Descriptor ? static_cast<std::size_t>(after) : 0);
            reclaimed();
            pass.cleanup();
        }
    }
    exactSets(kind == Failure::Descriptor ? static_cast<std::size_t>(after) : 0);
    CHECK(layoutCreates == 1 && layoutDestroys == 1 && samplerCreates == 1 && samplerDestroys == 1);
    reclaimed();
}

void successful(mgfx::vk::Context& ctx, mgfx::vk::DescriptorAllocator& allocator,
                std::uint32_t frames, bool explicitCleanup) {
    using namespace mgfx;
    resetObservations();
    {
        AutoExposurePass pass(&ctx, &allocator, frames);
        empty(pass);
        pass.prepare();
        CHECK(pass.prepared() && pipelinePaths.size() == 2);
        const auto expectedSets = static_cast<std::size_t>(frames) * PresentationResourceKey::kMaxViews;
        REQUIRE(acquiredSets.size() == expectedSets && sets == acquiredSets && releasedSets.empty(),
                "successful descriptor cardinality and ownership");
        CHECK(descriptorAttempts == static_cast<int>(expectedSets) && descriptorWrites == static_cast<int>(expectedSets));
        auto expected = pipelinePaths;
        std::sort(expected.begin(), expected.end());
        expected.erase(std::unique(expected.begin(), expected.end()), expected.end());
        const auto report = pass.shaderArtifacts();
        CHECK(report.pipelineCount == 2 && report.paths == expected && report.paths.size() == 2);
        CHECK(report.paths == (std::vector<std::string>{"shaders/exposure_average.comp.spv", "shaders/exposure_histogram.comp.spv"}));
        auto copy = pass.shaderArtifacts();
        copy.pipelineCount = 0;
        copy.paths.clear();
        CHECK(pass.shaderArtifacts().pipelineCount == 2 && pass.shaderArtifacts().paths == expected);
        rejected([&] { pass.prepare(); });
        CHECK(pass.shaderArtifacts().paths == expected && pass.shaderArtifacts().pipelineCount == 2);
        if (explicitCleanup) {
            pass.cleanup();
            empty(pass);
            CHECK(report.pipelineCount == 2 && report.paths == expected);
            exactSets(expectedSets);
            reclaimed();
            pass.cleanup();
            empty(pass);
            exactSets(expectedSets);
        }
    }
    exactSets(static_cast<std::size_t>(frames) * PresentationResourceKey::kMaxViews);
    CHECK(layoutCreates == 1 && layoutDestroys == 1 && samplerCreates == 1 && samplerDestroys == 1);
    reclaimed();
}

int main(int argc, char** argv) {
    using namespace mgfx;
    vk::Context ctx;
    vk::DescriptorAllocator allocator(ctx, 32, {});
    const std::string scenario = argc == 1 ? "all" : argv[1];
    CHECK(argc <= 2 && (scenario == "all" || scenario == "sampler" || scenario == "descriptor"));
    if (scenario == "all" || scenario == "sampler") {
        samplerFailure(ctx, allocator, true);
        samplerFailure(ctx, allocator, false);
    }
    if (scenario == "all" || scenario == "descriptor") {
        for (bool explicitCleanup : {true, false}) {
            partialFailure(ctx, allocator, Failure::Descriptor, 2, explicitCleanup);
            for (std::uint32_t frames : {1u, 3u}) successful(ctx, allocator, frames, explicitCleanup);
        }
    }
    if (scenario == "all") {
        for (const auto [kind, after] : std::vector<std::pair<Failure, int>>{
                 {Failure::Pipeline, 0}, {Failure::Pipeline, 1}, {Failure::Buffer, 2}}) {
            partialFailure(ctx, allocator, kind, after, true);
        }
    }
    std::puts("Auto exposure artifact owner checks passed");
}
