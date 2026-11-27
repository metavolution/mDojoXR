#include <ProceduralMaterialBakePlan.h>
#include "mgfx/vk/Context.h"
#include "ColdGraphicsCommands.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace witness {
void require(bool ok, const char* message) {
    if (!ok) { std::cerr << message << '\n'; std::exit(1); }
}
template<class T> T handle(std::uintptr_t n) { return reinterpret_cast<T>(n); }
struct Token {
    std::string name;
    explicit Token(std::string n) : name(std::move(n)) {}
    ~Token();
};
struct Barrier { VkCommandBuffer cmd; VkDependencyInfo dependency; VkBufferMemoryBarrier2 buffer; };
struct Record { VkCommandBuffer cmd; const void* program; VkBuffer scratch; std::uint32_t seed, family; const void* output; };
struct State {
    int validations = 0, imageCalls = 0, imagesCreated = 0, scratchCreated = 0, programCreated = 0;
    int pools = 0, submits = 0, waits = 0, ends = 0;
    int failImage = 0; bool failProgram = false, failEnd = false;
    VkResult submitResult = VK_SUCCESS; std::vector<VkResult> waitResults;
    bool poolLive = false;
    std::vector<std::string> events;
    std::vector<std::weak_ptr<Token>> referenced;
    std::vector<Barrier> barriers; std::vector<Record> records;
} state;
Token::~Token() { state.events.push_back("release:" + name); }
std::shared_ptr<Token> token(const std::string& name) {
    auto t = std::make_shared<Token>(name); state.referenced.push_back(t); return t;
}
void allAlive(const char* error) {
    for (const auto& t : state.referenced) require(!t.expired(), error);
}
void allReleased() {
    for (const auto& t : state.referenced) require(t.expired(), "resource leaked");
}
void reset() { state = State{}; }
}
namespace mgfx::vk {
[[noreturn]] void throwVk(const char*, VkResult result, const char*, int) { throw VulkanError("Vulkan error", result); }
}
using namespace witness;
extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkCreateCommandPool(VkDevice, const VkCommandPoolCreateInfo*, const VkAllocationCallbacks*, VkCommandPool* pool) {
    ++state.pools; state.poolLive = true; state.events.push_back("pool-create"); *pool = handle<VkCommandPool>(1); return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyCommandPool(VkDevice, VkCommandPool, const VkAllocationCallbacks*) {
    state.events.push_back("pool-destroy"); state.poolLive = false;
}
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateCommandBuffers(VkDevice, const VkCommandBufferAllocateInfo*, VkCommandBuffer* cmd) {
    *cmd = handle<VkCommandBuffer>(2); return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(VkCommandBuffer, const VkCommandBufferBeginInfo*) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkEndCommandBuffer(VkCommandBuffer) {
    ++state.ends; state.events.push_back("end"); return state.failEnd ? VK_ERROR_UNKNOWN : VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue, std::uint32_t, const VkSubmitInfo2*, VkFence) {
    ++state.submits; state.events.push_back("submit"); return state.submitResult;
}
VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle(VkQueue) {
    allAlive("resources released during wait"); require(state.poolLive, "pool released during wait");
    ++state.waits; state.events.push_back("wait");
    const auto i = static_cast<std::size_t>(state.waits - 1);
    return i < state.waitResults.size() ? state.waitResults[i] : VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer cmd, const VkDependencyInfo* dep) {
    require(dep->bufferMemoryBarrierCount == 1 && dep->pBufferMemoryBarriers, "barrier count");
    state.barriers.push_back({cmd, *dep, *dep->pBufferMemoryBarriers});
    state.barriers.back().dependency.pBufferMemoryBarriers = nullptr; state.events.push_back("barrier");
}
}
namespace mgfx::nature {
using detail::BakePlan;
struct SurfaceMaterialImages {
    std::uint32_t seed; std::vector<std::shared_ptr<Token>> images;
};
struct Scratch { std::shared_ptr<Token> lifetime; VkBuffer handle() const { return witness::handle<VkBuffer>(3); } };
struct BakeProgram {
    std::shared_ptr<Token> lifetime;
    BakeProgram(vk::Context&, VkBuffer scratch, VkDeviceSize size) {
        require(scratch == witness::handle<VkBuffer>(3) && size == detail::makeBakePlan(512, UINT64_MAX).scratchBytes, "program scratch arguments");
        ++state.programCreated;
        if (state.failProgram) throw std::runtime_error("program failure");
        lifetime = token("program");
    }
};
BakePlan validateBakeDevice(vk::Context&, std::uint32_t extent, std::uint64_t budget, std::size_t count = 1) {
    ++state.validations; return detail::makeBakePlan(extent, budget, count);
}
std::shared_ptr<SurfaceMaterialImages> createBakeImages(vk::Context&, const SurfaceMaterialRecipe& recipe, const BakePlan&) {
    ++state.imageCalls;
    auto result = std::make_shared<SurfaceMaterialImages>(); result->seed = recipe.seed;
    for (int i = 0; i < 3; ++i) {
        ++state.imagesCreated;
        if (state.imagesCreated == state.failImage) throw std::runtime_error("image failure");
        result->images.push_back(token("image"));
    }
    return result;
}
std::unique_ptr<Scratch> makeScratch(vk::Context&, const BakePlan&) {
    ++state.scratchCreated; return std::make_unique<Scratch>(token("scratch"));
}
void recordBake(VkCommandBuffer cmd, const BakeProgram& program, VkBuffer scratch,
                const SurfaceMaterialRecipe& recipe, const MaterialGeneratePush& requested,
                const BakePlan&, const SurfaceMaterialImages& output) {
    require(state.poolLive, "recording after command pool destruction");
    require(requested.seed == recipe.seed && requested.family == static_cast<std::uint32_t>(recipe.family), "requested recipe order");
    state.records.push_back({cmd, &program, scratch, recipe.seed, requested.family, &output}); state.events.push_back("record");
}
#include "bake_materials.inc"
}
namespace {
using namespace mgfx::nature;
using Result = std::vector<std::shared_ptr<const SurfaceMaterialImages>>;
constexpr std::uint32_t extent = 512;
constexpr std::uint64_t budget = UINT64_MAX;
std::vector<SurfaceMaterialRecipe> recipes() {
    std::vector<SurfaceMaterialRecipe> r(3); r[0].seed = 11; r[1].seed = 22; r[2].seed = 33;
    r[1].family = MaterialFamily::FoliageCard; r[2].family = MaterialFamily::BankFoliageCard; return r;
}
void testAdmission(mgfx::vk::Context& ctx) {
    reset(); auto empty = bakeMaterials(ctx, {}, 0, 0);
    require(empty.empty() && state.validations == 0 && state.pools == 0 && state.imageCalls == 0 && state.submits == 0, "empty batch did work");
    auto r = recipes();
    bool threw = false; try { (void)bakeMaterials(ctx, r, extent, 1); } catch (const std::exception&) { threw = true; }
    require(threw && state.imageCalls == 0 && state.scratchCreated == 0 && state.programCreated == 0 && state.pools == 0 && state.submits == 0, "budget admission allocated resources");
    reset(); threw = false;
    const auto footprint = materialBakeFootprint(extent);
    try { (void)bakeMaterials(ctx, r, extent, footprint.scratchBytes + footprint.outputBytes); }
    catch (const std::exception&) { threw = true; }
    require(threw && state.imageCalls == 0 && state.scratchCreated == 0 && state.programCreated == 0 && state.pools == 0 && state.submits == 0, "aggregate budget admission allocated resources");
    reset(); r.back().generatorVersion = 0; threw = false;
    try { (void)bakeMaterials(ctx, r, extent, budget); } catch (const std::invalid_argument&) { threw = true; }
    require(threw && state.imageCalls == 0 && state.scratchCreated == 0 && state.programCreated == 0 && state.pools == 0 && state.submits == 0, "later recipe not prevalidated");
}
void checkSuccess(mgfx::vk::Context& ctx, std::vector<SurfaceMaterialRecipe> r) {
    reset(); Result result;
    try { result = bakeMaterials(ctx, r, extent, budget); } catch (const std::exception&) { require(false, "successful batch threw"); }
    require(result.size() == r.size() && state.records.size() == r.size(), "batch result count");
    require(state.validations == 1 && state.imageCalls == static_cast<int>(r.size()) && state.scratchCreated == 1 && state.programCreated == 1 && state.pools == 1, "shared resource counts");
    require(state.ends == 1 && state.submits == 1 && state.waits == 1, "success submit and wait counts");
    require(state.barriers.size() == r.size() - 1, "scratch barrier count");
    auto plan = detail::makeBakePlan(extent, budget, r.size());
    const auto stages = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    const auto accesses = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
    for (std::size_t i = 0; i < r.size(); ++i) {
        const auto& record = state.records[i];
        require(result[i]->seed == r[i].seed && record.output == result[i].get() && record.seed == r[i].seed && record.family == static_cast<std::uint32_t>(r[i].family), "batch output order");
        require(record.cmd == state.records[0].cmd && record.scratch == state.records[0].scratch && record.program == state.records[0].program, "batch shared identities");
        require(result[i]->images.size() == 3, "batch image count");
        for (std::size_t channel = 0; channel < result[i]->images.size(); ++channel) {
            for (std::size_t prior = 0; prior <= i; ++prior) {
                const auto limit = prior == i ? channel : result[prior]->images.size();
                for (std::size_t other = 0; other < limit; ++other)
                    require(result[i]->images[channel].get() != result[prior]->images[other].get(), "batch image identity");
            }
        }
        for (std::size_t j = 0; j < i; ++j) require(result[i].get() != result[j].get(), "batch output identity");
        if (i) {
            const auto& b = state.barriers[i - 1];
            require(b.cmd == record.cmd && b.dependency.sType == VK_STRUCTURE_TYPE_DEPENDENCY_INFO && b.dependency.dependencyFlags == 0 && b.dependency.memoryBarrierCount == 0 && b.dependency.imageMemoryBarrierCount == 0 &&
                    b.buffer.sType == VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2 && b.buffer.srcStageMask == stages && b.buffer.dstStageMask == stages && b.buffer.srcAccessMask == accesses && b.buffer.dstAccessMask == accesses &&
                    b.buffer.srcQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED && b.buffer.dstQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED && b.buffer.buffer == record.scratch && b.buffer.offset == 0 && b.buffer.size == plan.scratchBytes, "scratch barrier arguments");
        }
    }
    std::vector<std::string> sequence;
    for (const auto& event : state.events) if (event == "record" || event == "barrier") sequence.push_back(event);
    std::vector<std::string> expected;
    for (std::size_t i = 0; i < r.size(); ++i) { if (i) expected.push_back("barrier"); expected.push_back("record"); }
    require(sequence == expected, "scratch barrier order");
    result.clear(); allReleased();
}
void checkFailure(mgfx::vk::Context& ctx, int mode) {
    reset(); auto r = recipes();
    if (mode == 0) state.failImage = 5;
    if (mode == 1) state.failProgram = true;
    if (mode == 2) state.failEnd = true;
    if (mode == 3) state.submitResult = VK_ERROR_UNKNOWN;
    if (mode == 4) state.waitResults = {VK_ERROR_UNKNOWN, VK_SUCCESS};
    Result result; bool threw = false; VkResult error = VK_SUCCESS; std::string message;
    try { result = bakeMaterials(ctx, r, extent, budget); }
    catch (const mgfx::vk::VulkanError& e) { threw = true; error = e.result(); }
    catch (const std::exception& e) { threw = true; message = e.what(); }
    require(threw && result.empty(), "failure returned partial batch");
    if (mode == 0) require(message == "image failure" && state.imageCalls == 2 && state.imagesCreated == 5 && state.scratchCreated == 0 && state.programCreated == 0 && state.pools == 0, "image failure path");
    if (mode == 1) require(message == "program failure" && state.imageCalls == 3 && state.imagesCreated == 9 && state.scratchCreated == 1 && state.programCreated == 1 && state.pools == 0, "program failure path");
    if (mode >= 2) require(error == VK_ERROR_UNKNOWN, "original Vulkan error not propagated");
    require(state.submits == (mode >= 3 ? 1 : 0), "failure submit count");
    require(state.waits == (mode == 3 ? 1 : mode == 4 ? 2 : 0), "failure wait count");
    allReleased();
    if (mode >= 2) {
        auto pool = std::find(state.events.begin(), state.events.end(), "pool-destroy");
        require(pool != state.events.end(), "command pool leaked");
        auto released = std::find_if(state.events.begin(), state.events.end(), [](const auto& e) { return e.starts_with("release:"); });
        require(pool < released, "resources released before command pool");
    }
}
}
int main() {
    mgfx::vk::Context ctx;
    testAdmission(ctx);
    auto r = recipes(); checkSuccess(ctx, {r.front()}); checkSuccess(ctx, r);
    for (int mode = 0; mode < 5; ++mode) checkFailure(ctx, mode);
    std::cout << "cold batch checks passed\n";
}
