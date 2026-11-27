#include <vulkan/vulkan_core.h>
#include "mgfx/PresentationResourceKey.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <vector>
namespace {
unsigned checks = 0;
void check(bool okay, const char* message) { ++checks; if (!okay) throw std::runtime_error(message); }
template<class H> H handle(std::uintptr_t v) {
    if constexpr (std::is_pointer_v<H>) return reinterpret_cast<H>(v); else return static_cast<H>(v);
}
struct Sink {
    unsigned updates = 0, begins = 0, ends = 0, draws = 0;
    VkImageView updatedView = VK_NULL_HANDLE;
    VkSampler updatedSampler = VK_NULL_HANDLE;
    VkImageLayout updatedLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    std::uint32_t colorCount = 0, boundCount = 0;
    bool hasDepth = false;
    VkAttachmentLoadOp load = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    std::array<VkDescriptorSet, 3> sets{};
    int boundPipeline = 0;
} sink;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, std::uint32_t count,
    const VkWriteDescriptorSet* writes, std::uint32_t, const VkCopyDescriptorSet*) {
    check(count == 1 && writes[0].descriptorCount == 1, "unexpected depth update");
    ++sink.updates; sink.updatedView = writes[0].pImageInfo->imageView;
    sink.updatedSampler = writes[0].pImageInfo->sampler; sink.updatedLayout = writes[0].pImageInfo->imageLayout;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdBeginRendering(VkCommandBuffer, const VkRenderingInfo* rendering) {
    ++sink.begins; sink.colorCount = rendering->colorAttachmentCount;
    sink.hasDepth = rendering->pDepthAttachment != nullptr; sink.load = rendering->pColorAttachments[0].loadOp;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdEndRendering(VkCommandBuffer) { ++sink.ends; }
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout,
    std::uint32_t first, std::uint32_t count, const VkDescriptorSet* sets, std::uint32_t, const std::uint32_t*) {
    check(first == 0 && count == 3, "incorrect descriptor set sequence");
    sink.boundCount = count; for (unsigned i=0; i<3; ++i) sink.sets[i] = sets[i];
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdDraw(VkCommandBuffer, std::uint32_t vertices,
    std::uint32_t instances, std::uint32_t, std::uint32_t) {
    check(vertices == 3 && instances == 1, "media draw not fullscreen triangle"); ++sink.draws;
}
namespace mgfx {
namespace vk {
struct Context { struct Device { VkDevice logical() const { return handle<VkDevice>(1); } }; Device device() { return {}; } };
struct DescriptorAllocator { std::uintptr_t next = 100; VkDescriptorSet allocate(VkDescriptorSetLayout) { return handle<VkDescriptorSet>(next++); } };
struct Pipeline {
    int id;
    void bindAndSetViewport(VkCommandBuffer, VkExtent2D, VkOffset2D) const { sink.boundPipeline = id; }
    VkPipelineLayout layout() const { return handle<VkPipelineLayout>(id); }
};
}
struct ProceduralWorldPass {
    enum class MediaKind : std::uint8_t { Mist, Environment };
#include "media_structs.inc"
    struct Config { std::uint32_t framesInFlight = 2; } m_config;
    vk::Context context; vk::Context* m_ctx = &context;
    VkDescriptorSetLayout m_mediaDepthLayout = VK_NULL_HANDLE;
    std::vector<PreparedMediaDepth> m_mediaDepthBindings;
    std::unique_ptr<vk::DescriptorAllocator> m_mediaDepthArena;
    std::unique_ptr<vk::Pipeline> m_mediaMistPipeline, m_mediaEnvironmentPipeline;
    unsigned resourceCreations = 0;
    void ensureMediaResources() {
        if (m_mediaDepthLayout) return;
        ++resourceCreations; m_mediaDepthLayout = handle<VkDescriptorSetLayout>(2);
        m_mediaDepthArena = std::make_unique<vk::DescriptorAllocator>();
        m_mediaDepthBindings.resize(m_config.framesInFlight * PresentationResourceKey::kMaxViews);
        m_mediaMistPipeline = std::make_unique<vk::Pipeline>(vk::Pipeline{1});
        m_mediaEnvironmentPipeline = std::make_unique<vk::Pipeline>(vk::Pipeline{2});
    }
    PreparedMediaDepth prepareMediaDepth(std::uint32_t, std::uint32_t, std::uint64_t,
                                        VkImage, VkImageView, VkSampler, VkExtent2D);
    void executeMedia(VkCommandBuffer, const PreparedMediaDraw&);
};
#include "media_methods.inc"
}
namespace {
using Pass = mgfx::ProceduralWorldPass;
constexpr VkExtent2D extent{64,32};
const auto command = handle<VkCommandBuffer>(5);
const auto image = handle<VkImage>(10);
const auto view = handle<VkImageView>(11);
const auto sampler = handle<VkSampler>(12);
Pass::PreparedMediaDraw makeDraw(Pass::PreparedMediaDepth depth, Pass::MediaKind kind = Pass::MediaKind::Mist) {
    return {.kind = kind, .viewSet = handle<VkDescriptorSet>(30),
            .producerSet = handle<VkDescriptorSet>(31), .depth = depth,
            .hdrTarget = handle<VkImageView>(32), .extent = extent, .offset = {0,0}};
}
void run() {
    Pass pass;
    check(pass.resourceCreations == 0 && pass.m_mediaDepthBindings.empty(), "idle media allocated resources");
    bool rejected = false;
    try { (void)pass.prepareMediaDepth(0,0,0,image,view,sampler,extent); }
    catch (const std::invalid_argument&) { rejected = true; }
    check(rejected && pass.resourceCreations == 0, "invalid input allocated media");
    auto first = pass.prepareMediaDepth(0,0,1,image,view,sampler,extent);
    check(first.valid() && sink.updates == 1 && sink.updatedView == view && sink.updatedSampler == sampler &&
          sink.updatedLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, "first depth binding incorrect");
    auto again = pass.prepareMediaDepth(0,0,1,image,view,sampler,extent);
    check(again.set == first.set && sink.updates == 1 && pass.resourceCreations == 1, "same binding rewritten");
    auto secondEye = pass.prepareMediaDepth(0,1,1,image,view,sampler,extent);
    check(secondEye.set != first.set && sink.updates == 2, "views shared a descriptor set");
    auto nextGeneration = pass.prepareMediaDepth(0,0,2,image,view,sampler,extent);
    check(nextGeneration.set == first.set && sink.updates == 3, "recycled handle did not update generation");
    rejected = false;
    try { pass.executeMedia(command, makeDraw(first)); } catch (const std::logic_error&) { rejected = true; }
    check(rejected && sink.begins == 0, "stale token began rendering");
    auto invalid = makeDraw(nextGeneration); invalid.offset.x = 1;
    rejected = false;
    try { pass.executeMedia(command, invalid); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected && sink.begins == 0, "offset accepted or recorded");
    auto draw = makeDraw(nextGeneration);
    pass.executeMedia(command, draw);
    check(sink.begins == 1 && sink.ends == 1 && sink.draws == 1 && sink.colorCount == 1 && !sink.hasDepth &&
          sink.load == VK_ATTACHMENT_LOAD_OP_LOAD && sink.boundPipeline == 1, "mist scope is not color-only load");
    check(sink.boundCount == 3 && sink.sets[0] == draw.viewSet && sink.sets[1] == draw.producerSet &&
          sink.sets[2] == nextGeneration.set, "wrong media descriptor order");
    pass.executeMedia(command, makeDraw(secondEye, Pass::MediaKind::Environment));
    check(sink.begins == 2 && sink.ends == 2 && sink.draws == 2 && sink.boundPipeline == 2,
          "environment did not select its own pipeline");
    auto missing = makeDraw(nextGeneration); missing.producerSet = VK_NULL_HANDLE;
    rejected = false;
    try { pass.executeMedia(command, missing); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected && sink.begins == 2, "null producer entered rendering");
}
}
int main() { try { run(); std::printf("media owner lifecycle: %u checks passed\n", checks); }
    catch (const std::exception& e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; } }
