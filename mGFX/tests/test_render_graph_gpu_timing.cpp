// The Python driver includes the actual RenderGraph timing methods in this
// fixture. Only the Vulkan device/query boundary and pending recording are stubbed.
#include <bits/stdc++.h>
#include "mgfx/vk/Common.h"
#include "mgfx/vk/FrameGpuTiming.h"
#include "mgfx/RenderTelemetry.h"
#define private public
#include "vk/RenderGraph.h"
#undef private

namespace {
std::size_t allocationCount = 0;
bool countAllocations = false;
VkResult queryResult = VK_SUCCESS;
std::array<std::uint64_t, 192> timestamps{};
std::uint32_t queryCalls = 0;
std::uint32_t lastFirstQuery = 0;
std::uint32_t lastQueryCount = 0;
bool timestampAvailable = false;
std::uint32_t poolsCreated = 0;
std::uint32_t poolsDestroyed = 0;
std::vector<std::pair<VkPipelineStageFlags2, std::uint32_t>> writes;
}

void* operator new(std::size_t size) {
    if (countAllocations) ++allocationCount;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

extern "C" VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceQueueFamilyProperties(
    VkPhysicalDevice, std::uint32_t* count, VkQueueFamilyProperties* properties) {
    *count = 1;
    if (properties) { *properties = {}; properties->timestampValidBits = 8; }
}
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkCreateQueryPool(
    VkDevice, const VkQueryPoolCreateInfo* info, const VkAllocationCallbacks*, VkQueryPool* pool) {
    ++poolsCreated;
    if (info->queryCount != 384) return VK_ERROR_INITIALIZATION_FAILED;
    *pool = reinterpret_cast<VkQueryPool>(1);
    return VK_SUCCESS;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkDestroyQueryPool(
    VkDevice, VkQueryPool, const VkAllocationCallbacks*) { ++poolsDestroyed; }
extern "C" VKAPI_ATTR void VKAPI_CALL fakeWriteTimestamp(
    VkCommandBuffer, VkPipelineStageFlags2 stage, VkQueryPool, std::uint32_t query) {
    writes.emplace_back(stage, query);
}
extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(
    VkDevice device, const char* name) {
    if (device != reinterpret_cast<VkDevice>(1) ||
        std::strcmp(name, "vkCmdWriteTimestamp2") != 0 || !timestampAvailable) return nullptr;
    return reinterpret_cast<PFN_vkVoidFunction>(&fakeWriteTimestamp);
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdResetQueryPool(
    VkCommandBuffer, VkQueryPool, std::uint32_t, std::uint32_t) {}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(
    VkCommandBuffer, const VkDependencyInfo*) {}
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkGetQueryPoolResults(
    VkDevice, VkQueryPool, std::uint32_t first, std::uint32_t count, std::size_t size,
    void* data, VkDeviceSize stride, VkQueryResultFlags flags) {
    ++queryCalls;
    lastFirstQuery = first;
    lastQueryCount = count;
    if (size != count * sizeof(std::uint64_t) || stride != sizeof(std::uint64_t) ||
        flags != VK_QUERY_RESULT_64_BIT) std::abort();
    if (queryResult == VK_SUCCESS) std::memcpy(data, timestamps.data(), size);
    return queryResult;
}

namespace mgfx::vk {
struct FakeDevice {
    VkPhysicalDeviceProperties props{};
    struct Families { std::uint32_t graphics = 0; };
    FakeDevice() { props.limits.timestampComputeAndGraphics = VK_TRUE; props.limits.timestampPeriod = 1000000.0f; }
    const VkPhysicalDeviceProperties& properties() const { return props; }
    VkPhysicalDevice physical() const { return reinterpret_cast<VkPhysicalDevice>(1); }
    VkDevice logical() const { return reinterpret_cast<VkDevice>(1); }
    Families queueFamilies() const { return {}; }
};
class Context {
public:
    const FakeDevice& device() const { return device_; }
private:
    FakeDevice device_;
};
#include "gpu_timing_methods.inc"
}

namespace {
using mgfx::vk::RenderGraph;
void check(bool value, const char* message) {
    if (!value) { std::fprintf(stderr, "%s\n", message); std::exit(1); }
}
void prepare(RenderGraph& graph, std::uint32_t slot, std::uint32_t count, char letter,
             std::uint64_t generation) {
    allocationCount = 0;
    countAllocations = true;
    auto& p = graph.m_pendingGpuTimingFrames[slot];
    p.resetMetadata();
    p.recorded = true;
    p.truncated = count == 96;
    p.passCount = count;
    p.targetGeneration = generation;
    p.viewCount = 2;
    p.viewPixelCounts = {123, 456};
    for (std::uint32_t i = 0; i < count; ++i) {
        p.passNames[i].assign(120, static_cast<char>(letter + i % 3));
        p.imageBarrierCounts[i] = i + 1;
        p.bufferBarrierCounts[i] = i + 2;
        timestamps[i * 2] = (250 + i * 2) & 255;
        timestamps[i * 2 + 1] = (251 + i * 2) & 255;
    }
    countAllocations = false;
    check(allocationCount == 0, "recorded metadata allocated after enable reservation");
}
void collectWithoutAllocations(RenderGraph& graph, std::uint32_t slot) {
    allocationCount = 0;
    countAllocations = true;
    graph.collectGpuTiming(slot);
    countAllocations = false;
    check(allocationCount == 0, "collector allocated after enable reservation");
}
void verify(const RenderGraph& graph, std::uint32_t count, char letter,
            std::uint64_t serial, std::uint64_t generation) {
    const auto& sample = graph.lastGpuTimingSample();
    check(sample.sampled && sample.submissionSerial == serial && sample.targetGeneration == generation,
          "sample metadata mismatch");
    check(sample.truncated == (count == 96) && sample.viewCount == 2 &&
          sample.viewPixelCounts == std::array<std::uint64_t, 2>{123, 456}, "view metadata mismatch");
    check(sample.passes.size() == count, "wrong pass count");
    check(sample.graphMilliseconds == count * 2 - 1 && sample.totalPassMilliseconds == count,
          "wrapped timestamps produced wrong graph or pass duration");
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& entry = sample.passes[i];
        check(entry.name.size() == 120 &&
              entry.name.find_first_not_of(static_cast<char>(letter + i % 3)) == std::string::npos &&
              entry.milliseconds == 1 && entry.imageBarrierCount == i + 1 &&
              entry.bufferBarrierCount == i + 2, "pass data mismatch");
    }
}
}

int main() {
    mgfx::vk::Context context;
    RenderGraph graph({.resources = 1, .passes = 96, .readsPerPass = 1, .writesPerPass = 1,
                       .imageExitsPerPass = 0, .nameBytes = 128, .callbackBytesPerPass = 0});
    check(!graph.enableGpuTiming(context, 2) && !graph.gpuTimingEnabled() &&
          graph.m_writeGpuTimestamp == nullptr && poolsCreated == 0,
          "missing device timestamp dispatch did not fail closed");
    timestampAvailable = true;
    check(graph.enableGpuTiming(context, 2), "enable failed");
    graph.m_phase = RenderGraph::Phase::Compiled;
    graph.m_passCount = 1;
    graph.m_passes[0].name = "dispatch-test";
    RenderGraph::GpuTimingContext timing{.frameSlot = 1};
    graph.execute(VK_NULL_HANDLE, nullptr, nullptr, &timing);
    check(writes == std::vector<std::pair<VkPipelineStageFlags2, std::uint32_t>>{
        {VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 192},
        {VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 193}},
        "pass markers did not use device dispatch with expected query indices");
    graph.disableGpuTiming();
    check(!graph.gpuTimingEnabled() && graph.m_writeGpuTimestamp == nullptr && poolsDestroyed == 1,
          "disable retained device dispatch or query pool");
    timestampAvailable = false;
    check(!graph.enableGpuTiming(context, 2) && !graph.gpuTimingEnabled() &&
          graph.m_writeGpuTimestamp == nullptr && poolsCreated == 1,
          "re-enable accepted stale dispatch");
    timestampAvailable = true;
    check(graph.enableGpuTiming(context, 2), "re-enable failed");
    prepare(graph, 1, 96, 'A', 101);
    graph.collectGpuTiming(1);
    graph.markGpuTimingSubmitted(1, 0);
    graph.collectGpuTiming(1);
    check(queryCalls == 0 && !graph.lastGpuTimingSample().sampled,
          "unaccepted recording reached query or published sample");
    mgfx::RenderFrameCpuTiming cpu{true, 1.0, 2.0, 3.0};
    graph.setGpuTimingCpuTiming(1, cpu);
    graph.markGpuTimingSubmitted(1, 11);
    graph.setGpuTimingCpuTiming(1, {true, 9.0, 9.0, 9.0});
    collectWithoutAllocations(graph, 1);
    check(lastFirstQuery == 192 && lastQueryCount == 192, "incorrect query range");
    verify(graph, 96, 'A', 11, 101);
    check(graph.lastGpuTimingSample().cpuTiming.graphRecordMilliseconds == 3.0,
          "CPU metadata was not preserved at submission");
    prepare(graph, 0, 1, 'D', 102);
    graph.markGpuTimingSubmitted(0, 12);
    collectWithoutAllocations(graph, 0);
    verify(graph, 1, 'D', 12, 102);
    prepare(graph, 1, 96, 'G', 103);
    graph.markGpuTimingSubmitted(1, 13);
    collectWithoutAllocations(graph, 1);
    verify(graph, 96, 'G', 13, 103);
    prepare(graph, 0, 5, 'K', 104);
    graph.markGpuTimingSubmitted(0, 14);
    queryResult = VK_NOT_READY;
    collectWithoutAllocations(graph, 0);
    verify(graph, 96, 'G', 13, 103);
    const auto previousCalls = queryCalls;
    queryResult = VK_SUCCESS;
    collectWithoutAllocations(graph, 0);
    check(queryCalls == previousCalls, "failed query did not retire pending metadata");
    verify(graph, 96, 'G', 13, 103);
    prepare(graph, 0, 5, 'N', 105);
    graph.markGpuTimingSubmitted(0, 15);
    collectWithoutAllocations(graph, 0);
    verify(graph, 5, 'N', 15, 105);
    // Full-width counters wrap by unsigned arithmetic without shifting by 64.
    graph.m_gpuTimestampValidBits = 64;
    prepare(graph, 0, 2, 'Q', 106);
    timestamps[0] = UINT64_MAX - 1;
    timestamps[1] = UINT64_MAX;
    timestamps[2] = 0;
    timestamps[3] = 1;
    graph.markGpuTimingSubmitted(0, 16);
    collectWithoutAllocations(graph, 0);
    verify(graph, 2, 'Q', 16, 106);
    std::puts("RenderGraph GPU timing collector passed");
}
