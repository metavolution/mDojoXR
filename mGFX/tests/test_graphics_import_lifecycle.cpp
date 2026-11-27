// The ledger and public import records are extracted verbatim at test time.
#include <vulkan/vulkan_core.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace {
unsigned checks = 0;
void check(bool condition, const char* message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
template<class Handle> Handle handle(std::uintptr_t id) {
    if constexpr (std::is_pointer_v<Handle>) return reinterpret_cast<Handle>(id);
    else return static_cast<Handle>(id);
}
struct BarrierSink {
    unsigned calls = 0;
    std::vector<VkImageMemoryBarrier2> images;
    std::vector<VkBufferMemoryBarrier2> buffers;
} sink;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo* info) {
    ++sink.calls;
    sink.images.clear(); sink.buffers.clear();
    if (info->imageMemoryBarrierCount)
        sink.images.assign(info->pImageMemoryBarriers, info->pImageMemoryBarriers + info->imageMemoryBarrierCount);
    if (info->bufferMemoryBarrierCount)
        sink.buffers.assign(info->pBufferMemoryBarriers, info->pBufferMemoryBarriers + info->bufferMemoryBarrierCount);
}

namespace mgfx {
namespace vk {
struct Image {
    std::uintptr_t id;
    VkDeviceSize bytes;
    std::uint32_t levels;
    VkImage handle() const { return ::handle<VkImage>(id); }
    std::uint32_t mipLevels() const { return levels; }
    VkDeviceSize allocationSize() const { return bytes; }
};
struct Buffer {
    std::uintptr_t id;
    VkDeviceSize bytes;
    VkBuffer handle() const { return ::handle<VkBuffer>(id); }
    VkDeviceSize size() const { return bytes; }
};
struct RenderGraph {
    std::function<void(VkCommandBuffer)> callback;
    bool failBuild = false;
    unsigned builds = 0;
    struct Builder {
        RenderGraph& graph;
        std::function<void(VkCommandBuffer)> callback;
        template<class F> Builder& execute(F&& f) { callback = std::forward<F>(f); return *this; }
        void build() {
            if (graph.failBuild) throw std::runtime_error("build failure");
            ++graph.builds;
            graph.callback = std::move(callback);
        }
    };
    Builder addPass(const char* name) {
        check(std::string(name) == "GraphicsImportAcquire", "unexpected graph pass");
        return {*this, {}};
    }
    void record() {
        check(bool(callback), "missing acquire callback");
        auto fn = std::move(callback);
        callback = {};
        fn(VK_NULL_HANDLE);
    }
};
}
#include "graphics_imports.inc"
}

namespace {
using namespace mgfx;
constexpr auto maximum = std::numeric_limits<std::uint64_t>::max();
std::weak_ptr<vk::Buffer> enqueueBuffer(GraphicsImportQueue& queue, std::uintptr_t id, VkDeviceSize bytes = 32) {
    auto owner = std::make_shared<vk::Buffer>(vk::Buffer{id, bytes});
    std::weak_ptr<vk::Buffer> weak = owner;
    const std::array imports{GraphicsBufferImport{owner, 0, bytes}};
    check(queue.enqueue({}, imports), "buffer admission failed");
    return weak;
}
bool admitsBuffer(GraphicsImportQueue& queue, std::uintptr_t id, VkDeviceSize bytes = 32) {
    auto owner = std::make_shared<vk::Buffer>(vk::Buffer{id, bytes});
    const std::array imports{GraphicsBufferImport{owner, 0, bytes}};
    return queue.enqueue({}, imports);
}
void lifecycle() {
    GraphicsImportQueue queue(1, 2, 1, 32);
    vk::RenderGraph graph;
    queue.registerAcquirePass(graph);
    check(graph.builds == 0 && sink.calls == 0, "idle queue registered a pass");
    auto owner = enqueueBuffer(queue, 1);
    queue.collectCompleted(maximum);
    check(!owner.expired(), "pending owner released");
    queue.registerAcquirePass(graph);
    queue.collectCompleted(maximum);
    check(!owner.expired(), "prepared owner released");
    graph.record();
    queue.collectCompleted(maximum);
    check(!owner.expired() && !admitsBuffer(queue, 2), "recorded owner or capacity released");
    queue.settle(9);
    queue.collectCompleted(8);
    check(!owner.expired() && !admitsBuffer(queue, 2), "in-flight owner or capacity released");
    queue.collectCompleted(9);
    check(owner.expired() && admitsBuffer(queue, 2), "completion did not restore capacity and bytes");
}
void buildFailureAndOverlap() {
    GraphicsImportQueue queue(1, 2, 2, 64);
    vk::RenderGraph graph;
    auto first = enqueueBuffer(queue, 3);
    graph.failBuild = true;
    bool failed = false;
    try { queue.registerAcquirePass(graph); } catch (const std::runtime_error&) { failed = true; }
    check(failed && !first.expired(), "build failure lost pending owner");
    graph.failBuild = false;
    queue.registerAcquirePass(graph);
    auto second = enqueueBuffer(queue, 4);
    bool overlap = false;
    try { queue.registerAcquirePass(graph); } catch (const std::logic_error&) { overlap = true; }
    check(overlap && graph.builds == 1, "overlapping staged attempt accepted");
    graph.record();
    check(sink.buffers.size() == 1 && sink.buffers[0].buffer == handle<VkBuffer>(3), "new work joined staged attempt");
    queue.settle(7);
    queue.collectCompleted(7);
    check(first.expired() && !second.expired(), "new pending owner changed with earlier attempt");
    queue.registerAcquirePass(graph); graph.record(); queue.settle(8); queue.collectCompleted(8);
    check(second.expired(), "new work did not complete on next attempt");
}
void retriesAndQuarantine() {
    GraphicsImportQueue retry(0, 0, 1, 32);
    vk::RenderGraph graph;
    auto owner = enqueueBuffer(retry, 5);
    retry.registerAcquirePass(graph);
    retry.settle(15); // Accepted fallback did not execute the prepared pass.
    retry.collectCompleted(maximum);
    check(!owner.expired() && !admitsBuffer(retry, 6), "prepared fallback claimed acceptance");
    retry.registerAcquirePass(graph); graph.record(); retry.settle(0, false);
    retry.collectCompleted(maximum);
    check(!owner.expired(), "known rejection lost retry owner");
    retry.registerAcquirePass(graph); graph.record(); retry.settle(16); retry.collectCompleted(16);
    check(owner.expired() && admitsBuffer(retry, 6), "known rejection could not retry");

    GraphicsImportQueue unknown(0, 0, 2, 32);
    vk::RenderGraph unknownGraph;
    auto quarantined = enqueueBuffer(unknown, 7);
    unknown.registerAcquirePass(unknownGraph); unknownGraph.record(); unknown.settle(0, true);
    unknown.collectCompleted(maximum);
    check(!quarantined.expired(), "unknown submit released owner");
    check(!admitsBuffer(unknown, 8, 1), "unknown submit released byte budget");
    unknown.registerAcquirePass(unknownGraph);
    check(unknownGraph.builds == 1, "unknown submit retried quarantined work");
    GraphicsImportQueue slots(0, 0, 1, 64);
    vk::RenderGraph slotGraph;
    auto slotOwner = enqueueBuffer(slots, 9);
    slots.registerAcquirePass(slotGraph); slotGraph.record(); slots.settle(0, true);
    slots.collectCompleted(maximum);
    check(!slotOwner.expired() && !admitsBuffer(slots, 10, 1), "unknown submit released slot");
}
void barriers() {
    GraphicsImportQueue queue(3, 5, 2, 96);
    auto image = std::make_shared<vk::Image>(vk::Image{11, 64, 5});
    auto buffer = std::make_shared<vk::Buffer>(vk::Buffer{12, 32});
    const std::array images{GraphicsImageImport{image, {VK_IMAGE_ASPECT_COLOR_BIT, 1, 3, 0, 1},
        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT}};
    const std::array buffers{GraphicsBufferImport{buffer, 4, 12,
        VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT}};
    check(queue.enqueue(images, buffers), "barrier inputs refused");
    vk::RenderGraph graph;
    queue.registerAcquirePass(graph); graph.record();
    check(sink.images.size() == 1 && sink.buffers.size() == 1, "barrier count mismatch");
    const auto& i = sink.images[0];
    const auto& b = sink.buffers[0];
    check(i.image == image->handle() && i.subresourceRange.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT &&
          i.subresourceRange.baseMipLevel == 1 && i.subresourceRange.levelCount == 3 &&
          i.subresourceRange.baseArrayLayer == 0 && i.subresourceRange.layerCount == 1,
          "image barrier range mismatch");
    check(i.srcQueueFamilyIndex == 3 && i.dstQueueFamilyIndex == 5 &&
          i.srcStageMask == VK_PIPELINE_STAGE_2_NONE && i.srcAccessMask == VK_ACCESS_2_NONE &&
          i.dstStageMask == images[0].stages && i.dstAccessMask == images[0].access &&
          i.oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && i.newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
          "image acquire scope mismatch");
    check(b.buffer == buffer->handle() && b.offset == 4 && b.size == 12 &&
          b.srcQueueFamilyIndex == 3 && b.dstQueueFamilyIndex == 5 &&
          b.srcStageMask == VK_PIPELINE_STAGE_2_NONE && b.srcAccessMask == VK_ACCESS_2_NONE &&
          b.dstStageMask == buffers[0].stages && b.dstAccessMask == buffers[0].access,
          "buffer acquire scope mismatch");
    GraphicsImportQueue shared(4, 4, 2, 96);
    check(shared.enqueue(images, buffers), "shared family inputs refused");
    vk::RenderGraph sharedGraph;
    shared.registerAcquirePass(sharedGraph); sharedGraph.record();
    const auto& si = sink.images[0]; const auto& sb = sink.buffers[0];
    check(si.srcQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED && si.dstQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED &&
          si.srcStageMask == VK_PIPELINE_STAGE_2_COPY_BIT && si.srcAccessMask == VK_ACCESS_2_TRANSFER_WRITE_BIT &&
          si.oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && si.newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
          sb.srcQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED && sb.dstQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED &&
          sb.srcStageMask == VK_PIPELINE_STAGE_2_COPY_BIT && sb.srcAccessMask == VK_ACCESS_2_TRANSFER_WRITE_BIT,
          "shared family barrier scope mismatch");
}
}
int main() {
    try {
        lifecycle(); buildFailureAndOverlap(); retriesAndQuarantine(); barriers();
        std::printf("graphics import lifecycle: %u checks passed\n", checks);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1;
    }
}
