// Host fixture: production payload, setter and complete recorder are included below.
#include <vulkan/vulkan_core.h>
#include "mgfx/PresentationResourceKey.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace {
unsigned checks = 0;
void check(bool value, const char* message) { ++checks; if (!value) throw std::runtime_error(message); }
template<class H> H handle(std::uintptr_t value) {
    if constexpr (std::is_pointer_v<H>) return reinterpret_cast<H>(value);
    else return static_cast<H>(value);
}
struct Sink {
    unsigned barriers = 0, begins = 0, ends = 0, updates = 0, binds = 0, pipelines = 0, pushes = 0, draws = 0;
    std::vector<std::uint8_t> bytes;
    std::vector<VkImageMemoryBarrier2> primeBarriers;
    std::vector<VkRenderingAttachmentInfo> colors;
    VkRenderingAttachmentInfo depth{};
    VkRect2D area{};
    std::vector<VkDescriptorSet> sets;
    VkDescriptorSet updatedSet = VK_NULL_HANDLE;
    VkImageView updatedView = VK_NULL_HANDLE;
    VkExtent2D viewportExtent{};
    VkOffset2D viewportOffset{};
    unsigned actions() const { return barriers + begins + ends + updates + binds + pipelines + pushes + draws; }
} sink;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo* info) {
    ++sink.barriers; sink.primeBarriers.assign(info->pImageMemoryBarriers, info->pImageMemoryBarriers + info->imageMemoryBarrierCount);
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdBeginRendering(VkCommandBuffer, const VkRenderingInfo* info) {
    ++sink.begins; sink.area = info->renderArea;
    sink.colors.assign(info->pColorAttachments, info->pColorAttachments + info->colorAttachmentCount);
    if (info->pDepthAttachment) sink.depth = *info->pDepthAttachment;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdEndRendering(VkCommandBuffer) { ++sink.ends; }
extern "C" VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, std::uint32_t count, const VkWriteDescriptorSet* writes, std::uint32_t, const VkCopyDescriptorSet*) {
    check(count == 1 && writes[0].pImageInfo, "unexpected temporal update"); ++sink.updates;
    sink.updatedSet = writes[0].dstSet; sink.updatedView = writes[0].pImageInfo->imageView;
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, std::uint32_t first, std::uint32_t count, const VkDescriptorSet* sets, std::uint32_t, const std::uint32_t*) {
    check(first == 0, "descriptor binding did not start at set zero"); ++sink.binds; sink.sets.assign(sets, sets + count);
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, std::uint32_t offset, std::uint32_t size, const void* data) {
    check(offset == 0, "push offset changed"); ++sink.pushes;
    const auto* bytes = static_cast<const std::uint8_t*>(data); sink.bytes.assign(bytes, bytes + size);
}
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdDraw(VkCommandBuffer, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) { ++sink.draws; }

namespace mgfx {
struct NativeSampledImageView { bool present = false; bool valid() const { return present; } };
#include "payload_struct.inc"
struct FrameRenderPlan { ProceduralPayload proceduralPayload; bool writeNormalGBuffer = false, writeVelocityBuffer = false; };
struct FrameImageTarget {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    bool valid() const noexcept { return image != VK_NULL_HANDLE && view != VK_NULL_HANDLE; }
};
struct FrameSceneTargets {
    PresentationResourceKey key{};
    VkExtent2D extent{};
    VkFormat colorFormat = VK_FORMAT_R16G16B16A16_SFLOAT, depthFormat = VK_FORMAT_D32_SFLOAT;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    FrameImageTarget color, depth, normal, velocity;
};
struct FrameViewContext {
    std::uint32_t resourceViewSlot = 0;
    std::uint64_t targetGeneration = 0;
    VkDescriptorSet viewSet = VK_NULL_HANDLE;
    FrameSceneTargets sceneTargets{};
};
struct Engine {
    struct Path { bool direct = false; bool directForward() const { return direct; } } m_presentationPathPlan;
    ProceduralPayload m_proceduralPayload;
    void setProceduralPayload(const ProceduralPayload&);
};
namespace math { struct mat4 {}; }
namespace vk {
struct FrameContext { std::uint32_t frameIndex = 0; VkImageView depthImageView = VK_NULL_HANDLE; };
struct Context { struct Device { VkDevice logical() const { return handle<VkDevice>(1); } }; Device device() { return {}; } };
struct Pipeline {
    void bindAndSetViewport(VkCommandBuffer, VkExtent2D extent, VkOffset2D offset) const { ++sink.pipelines; sink.viewportExtent = extent; sink.viewportOffset = offset; }
    VkPipelineLayout layout() const { return handle<VkPipelineLayout>(1); }
};
}
struct HDRPass {
    struct Target { VkImage image = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; VkExtent2D extent{64, 32}; };
    struct Config { VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
        VkFormat hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT, depthFormat = VK_FORMAT_D32_SFLOAT; } cfg;
    const Config& config() const { return cfg; }
    VkExtent2D extent(std::uint32_t) const { return {64, 32}; }
    std::array<Target, 4> hdr{}, normal{}, velocity{}, depth{};
    HDRPass() {
        for (std::size_t i = 0; i < hdr.size(); ++i) {
            const auto make = [i](std::uintptr_t base) { return Target{handle<VkImage>(base + i * 2), handle<VkImageView>(base + i * 2 + 1), {64, 32}}; };
            hdr[i] = make(100); normal[i] = make(200); velocity[i] = make(300); depth[i] = make(400);
        }
    }
    Target& hdrTarget(std::uint32_t frame, std::uint32_t eye) { return hdr.at(PresentationResourceKey{frame, eye}.index(2)); }
    Target& normalTarget(std::uint32_t frame, std::uint32_t eye) { return normal.at(PresentationResourceKey{frame, eye}.index(2)); }
    Target& velocityTarget(std::uint32_t frame, std::uint32_t eye) { return velocity.at(PresentationResourceKey{frame, eye}.index(2)); }
    Target& depthTarget(std::uint32_t frame, std::uint32_t eye) { return depth.at(PresentationResourceKey{frame, eye}.index(2)); }
};
struct PostProcessPipeline { HDRPass hdr; std::uint64_t generation = 41; HDRPass* hdrPass() { return &hdr; } std::uint64_t targetGeneration() const { return generation; } };
struct ProceduralWorldPass {
    #include "prepared_geometry_struct.inc"
    bool m_geometryReady = true, m_temporalPrimed = false;
    struct Config { bool velocityBufferRequired = false; std::uint32_t framesInFlight = 2;
        VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_1_BIT; VkFormat hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT; } m_config;
    VkFormat m_depthFormat = VK_FORMAT_D32_SFLOAT;
    std::optional<VkFormat> m_pendingDepthFormat;
    vk::Context context; vk::Context* m_ctx = &context;
    std::vector<VkImageMemoryBarrier2> m_temporalPrimeBarriers = std::vector<VkImageMemoryBarrier2>(4);
    std::vector<VkImageView> m_boundTemporalViews = std::vector<VkImageView>(4, VK_NULL_HANDLE);
    std::vector<VkDescriptorSet> m_temporalDescriptorSets = {handle<VkDescriptorSet>(20), handle<VkDescriptorSet>(21), handle<VkDescriptorSet>(22), handle<VkDescriptorSet>(23)};
    std::vector<PreparedGeometryDraw> m_geometryDraws = std::vector<PreparedGeometryDraw>(4);
    std::vector<bool> m_geometryDrawSealed = std::vector<bool>(4);
    std::uint64_t m_temporalBarrierGeneration = 0;
    const HDRPass* m_temporalBarrierOwner = nullptr;
    VkSampler m_temporalSampler = handle<VkSampler>(1);
    std::array<std::unique_ptr<vk::Pipeline>, 4> m_pipelines, m_pipelinesGBuffer;
    std::unique_ptr<vk::Pipeline> m_mistPipeline = std::make_unique<vk::Pipeline>();
    std::unique_ptr<vk::Pipeline> m_mistPipelineGBuffer = std::make_unique<vk::Pipeline>();
    ProceduralWorldPass() { for (auto& p : m_pipelines) p = std::make_unique<vk::Pipeline>(); for (auto& p : m_pipelinesGBuffer) p = std::make_unique<vk::Pipeline>(); }
    std::size_t temporalIndex(std::uint32_t frame, std::uint32_t view) const { return PresentationResourceKey{frame, view}.index(m_config.framesInFlight); }
    void beginGeometryFrame(std::uint32_t);
    const PreparedGeometryDraw& prepareGeometryDraw(const vk::FrameContext&, const FrameViewContext&,
        const FrameRenderPlan&, PostProcessPipeline&, VkExtent2D, VkOffset2D);
    void execute(VkCommandBuffer, const PreparedGeometryDraw&);
    #include "invalidate_geometry.inc"
};
#include "payload_methods.inc"
}
namespace {
using namespace mgfx;
ProceduralPayload payload(std::uint32_t size, bool active = true) {
    ProceduralPayload p; p.descriptorSet = active ? handle<VkDescriptorSet>(3) : VK_NULL_HANDLE; p.pushConstantSize = size;
    for (std::size_t i = 0; i < p.pushConstants.size(); ++i) p.pushConstants[i] = static_cast<std::uint8_t>(i * 13U + 7U);
    std::memset(p.pushConstants.data() + 68, 0, 8); return p;
}
bool same(const ProceduralPayload& a, const ProceduralPayload& b) {
    return a.descriptorSet == b.descriptorSet && a.pushConstantSize == b.pushConstantSize && a.pushConstants == b.pushConstants &&
           a.sampledImage.present == b.sampledImage.present && a.resourceOwner == b.resourceOwner && a.retainedResourceBytes == b.retainedResourceBytes;
}
FrameViewContext viewFor(PostProcessPipeline& post, std::uint32_t frame, std::uint32_t eye) {
    FrameViewContext view;
    view.resourceViewSlot = eye; view.targetGeneration = post.generation;
    view.viewSet = handle<VkDescriptorSet>(50 + frame * 2 + eye);
    view.sceneTargets.key = {frame, eye}; view.sceneTargets.extent = {64, 32};
    const auto convert = [](const HDRPass::Target& t) { return FrameImageTarget{t.image, t.view}; };
    view.sceneTargets.color = convert(post.hdr.hdrTarget(frame, eye));
    view.sceneTargets.depth = convert(post.hdr.depthTarget(frame, eye));
    view.sceneTargets.normal = convert(post.hdr.normalTarget(frame, eye));
    view.sceneTargets.velocity = convert(post.hdr.velocityTarget(frame, eye));
    return view;
}
const ProceduralWorldPass::PreparedGeometryDraw& prepare(ProceduralWorldPass& pass,
        PostProcessPipeline& post, const FrameViewContext& view, const ProceduralPayload& p,
        std::uint32_t frame = 0, bool normal = false, bool velocity = false) {
    vk::FrameContext fc; fc.frameIndex = frame;
    FrameRenderPlan plan; plan.proceduralPayload = p;
    plan.writeNormalGBuffer = normal; plan.writeVelocityBuffer = velocity;
    return pass.prepareGeometryDraw(fc, view, plan, post, {64, 32}, {0, 0});
}
void execute(ProceduralWorldPass& pass, const ProceduralWorldPass::PreparedGeometryDraw& packet) {
    pass.execute(handle<VkCommandBuffer>(1), packet);
}
void rejectedNoActions(auto&& operation, const char* message) {
    sink = {}; bool rejected = false;
    try { operation(); } catch (const std::exception&) { rejected = true; }
    check(rejected, message); check(sink.actions() == 0, "rejected geometry performed native action");
}
void checkAttachment(const VkRenderingAttachmentInfo& att, VkImageView expected, VkImageLayout layout) {
    check(att.imageView == expected && att.imageLayout == layout, "attachment identity/layout changed");
    check(att.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD && att.storeOp == VK_ATTACHMENT_STORE_OP_STORE,
          "attachment must load and store");
}
void run() {
    Engine engine; auto original = payload(4); original.resourceOwner = std::make_shared<int>(9); original.retainedResourceBytes = 13;
    engine.setProceduralPayload(original);
    for (auto size : {0U, 4U, 76U, 128U}) {
        auto p = payload(size); engine.setProceduralPayload(p); check(same(engine.m_proceduralPayload, p), "valid setter changed payload");
        ProceduralWorldPass pass; PostProcessPipeline post; auto view = viewFor(post, 0, 0);
        sink = {}; const auto& packet = prepare(pass, post, view, p);
        check(sink.actions() == 0, "preparation performed native action"); execute(pass, packet);
        check(sink.begins == 1 && sink.draws == 1 && sink.ends == 1, "valid recording did not draw");
        check(sink.pushes == (size ? 1U : 0U), "valid push count incorrect");
        check(sink.bytes.size() == size && std::equal(sink.bytes.begin(), sink.bytes.end(), p.pushConstants.begin()), "valid push bytes changed");
    }
    engine.setProceduralPayload(original);
    for (auto size : {132U, 129U, 0xffffffffU, 1U, 3U, 127U}) {
        auto p = payload(size); bool rejected = false;
        try { engine.setProceduralPayload(p); } catch (const std::invalid_argument&) { rejected = true; }
        check(rejected, size > 128U ? "setter accepted out-of-bounds size" : "setter accepted unaligned size");
        check(same(engine.m_proceduralPayload, original), "rejected setter changed previous payload");
        ProceduralWorldPass pass; PostProcessPipeline post; auto view = viewFor(post, 0, 0);
        rejectedNoActions([&] { (void)prepare(pass, post, view, p); }, "preparation accepted malformed size");
        auto malformed = prepare(pass, post, view, original); malformed.pushConstantSize = size;
        rejectedNoActions([&] { execute(pass, malformed); }, "recorder accepted malformed size");
    }
    auto disabled = payload(129, false); engine.m_presentationPathPlan.direct = true; engine.setProceduralPayload(disabled);
    check(same(engine.m_proceduralPayload, disabled), "disabled malformed payload refused");
    { ProceduralWorldPass p; PostProcessPipeline targets; auto view = viewFor(targets, 0, 0);
      rejectedNoActions([&] { (void)prepare(p, targets, view, disabled); }, "disabled payload admitted as geometry"); }
    bool rejected = false; try { engine.setProceduralPayload(payload(4)); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected && same(engine.m_proceduralPayload, disabled), "Direct payload refusal lost");
    engine.m_presentationPathPlan.direct = false;
    auto mist = payload(76); const std::uint32_t stage = 0x4D495354U; std::memcpy(mist.pushConstants.data() + 72, &stage, sizeof(stage));
    rejected = false; try { engine.setProceduralPayload(mist); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected && same(engine.m_proceduralPayload, disabled), "mist owner refusal lost");
    mist.sampledImage.present = true; mist.resourceOwner = std::make_shared<int>(1); engine.setProceduralPayload(mist);
    check(same(engine.m_proceduralPayload, mist), "owned mist refused");
    struct Typed { std::uint32_t value; }; ProceduralPayload typed; typed.setPushConstants(Typed{0x12345678});
    check(typed.pushConstantSize == sizeof(Typed) && typed.validPushConstants(), "typed payload invalid");

    // Prepare both eyes before executing either. Mutate all caller-owned inputs
    // afterward so the recorders must consume their own sealed snapshots.
    ProceduralWorldPass pass; PostProcessPipeline post;
    auto left = viewFor(post, 1, 0), right = viewFor(post, 1, 1);
    auto a = payload(8), b = payload(8); b.pushConstants[0] ^= 0x5a; b.descriptorSet = handle<VkDescriptorSet>(33);
    const auto expectedA = a; const auto expectedB = b; const auto expectedLeft = left; const auto expectedRight = right;
    const auto previousLeft = post.hdr.hdrTarget(0, 0), previousRight = post.hdr.hdrTarget(0, 1);
    sink = {}; const auto& first = prepare(pass, post, left, a, 1);
    const auto& second = prepare(pass, post, right, b, 1);
    check(&first != &second && sink.actions() == 0, "preparing eyes aliases packets or performs native action");
    a.pushConstants.fill(0); b.pushConstants.fill(0); left.viewSet = right.viewSet = VK_NULL_HANDLE;
    post.hdr.hdrTarget(1, 0).view = VK_NULL_HANDLE;
    post.hdr.hdrTarget(0, 0).view = VK_NULL_HANDLE;
    post.hdr.hdrTarget(0, 0).image = VK_NULL_HANDLE;
    auto* owner = &pass; const auto* geometryDraw = &first;
    #include "geometry_callback.inc"
    static_assert(sizeof(callback) <= 128 && std::is_trivially_copyable_v<decltype(callback)>);
    callback(handle<VkCommandBuffer>(1));
    check(sink.barriers == 1 && sink.primeBarriers.size() == 4, "temporal images were not primed once");
    check(sink.primeBarriers[0].image == previousLeft.image && sink.primeBarriers[1].image == previousRight.image &&
          sink.primeBarriers[0].oldLayout == VK_IMAGE_LAYOUT_UNDEFINED &&
          sink.primeBarriers[0].newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, "prime barriers were not frozen");
    check(sink.updatedView == previousLeft.view && sink.updatedSet == handle<VkDescriptorSet>(22), "left previous frame/view descriptor incorrect");
    check(sink.sets == std::vector<VkDescriptorSet>{expectedLeft.viewSet, expectedA.descriptorSet, handle<VkDescriptorSet>(22)}, "left descriptor sets incorrect");
    check(sink.bytes == std::vector<std::uint8_t>(expectedA.pushConstants.begin(), expectedA.pushConstants.begin() + 8), "left push snapshot changed");
    check(sink.colors.size() == 1, "HDR-only attachment count incorrect");
    checkAttachment(sink.colors[0], expectedLeft.sceneTargets.color.view, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    checkAttachment(sink.depth, expectedLeft.sceneTargets.depth.view, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
    check(sink.area.extent.width == 64 && sink.area.extent.height == 32 && sink.area.offset.x == 0 && sink.area.offset.y == 0 &&
          sink.viewportExtent.width == 64 && sink.viewportExtent.height == 32 && sink.viewportOffset.x == 0 && sink.viewportOffset.y == 0,
          "render area or viewport changed");
    sink = {}; execute(pass, second);
    check(sink.barriers == 0 && sink.updates == 1 && sink.updatedView == previousRight.view && sink.updatedSet == handle<VkDescriptorSet>(23), "right previous frame/view descriptor incorrect");
    check(sink.sets == std::vector<VkDescriptorSet>{expectedRight.viewSet, expectedB.descriptorSet, handle<VkDescriptorSet>(23)}, "right descriptor sets incorrect");
    check(sink.bytes == std::vector<std::uint8_t>(expectedB.pushConstants.begin(), expectedB.pushConstants.begin() + 8), "right push snapshot changed");
    checkAttachment(sink.colors[0], expectedRight.sceneTargets.color.view, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    sink = {}; execute(pass, second); check(sink.barriers == 0 && sink.updates == 0, "temporal descriptor cache missed");
    pass.invalidateTemporalHistory();
    rejectedNoActions([&] { execute(pass, second); }, "invalidated packet recorded");

    for (unsigned count : {2U, 3U}) {
        ProceduralWorldPass p; p.m_config.velocityBufferRequired = count == 3;
        PostProcessPipeline targets; auto view = viewFor(targets, 0, 0);
        sink = {}; const auto& packet = prepare(p, targets, view, original, 0, true, count == 3);
        check(sink.actions() == 0, "attachment preparation performed native action"); execute(p, packet);
        check(sink.colors.size() == count, "G-buffer attachment count incorrect");
        checkAttachment(sink.colors[0], view.sceneTargets.color.view, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        checkAttachment(sink.colors[1], view.sceneTargets.normal.view, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        if (count == 3) checkAttachment(sink.colors[2], view.sceneTargets.velocity.view, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        checkAttachment(sink.depth, view.sceneTargets.depth.view, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
    }
    // A rejected second declaration must leave the already sealed draw intact.
    ProceduralWorldPass p; PostProcessPipeline targets; auto view = viewFor(targets, 0, 0);
    const auto& sealed = prepare(p, targets, view, original);
    rejectedNoActions([&] { (void)prepare(p, targets, view, payload(8)); }, "duplicate slot accepted");
    execute(p, sealed); check(sink.bytes == std::vector<std::uint8_t>(original.pushConstants.begin(), original.pushConstants.begin() + 4), "rejected duplicate overwrote packet");
    p.beginGeometryFrame(0);
    auto bad = view; bad.sceneTargets.color.view = VK_NULL_HANDLE;
    rejectedNoActions([&] { (void)prepare(p, targets, bad, original); }, "invalid target accepted");
    check(sealed.producerSet == original.descriptorSet && sealed.pushConstantSize == 4 &&
          std::equal(sealed.pushConstants.begin(), sealed.pushConstants.begin() + 4, original.pushConstants.begin()), "rejected preparation overwrote packet");
    bad = view; bad.sceneTargets.key.viewSlot = 1;
    rejectedNoActions([&] { (void)prepare(p, targets, bad, original); }, "wrong resource key accepted");
    bad = view; bad.resourceViewSlot = 2;
    rejectedNoActions([&] { (void)prepare(p, targets, bad, original); }, "out-of-range key accepted");
    bad = view; ++bad.targetGeneration;
    rejectedNoActions([&] { (void)prepare(p, targets, bad, original); }, "wrong target generation accepted");
    bad = view; bad.sceneTargets.extent.width = 0;
    rejectedNoActions([&] { (void)prepare(p, targets, bad, original); }, "invalid target size accepted");
    bad = view; bad.sceneTargets.samples = VK_SAMPLE_COUNT_4_BIT;
    rejectedNoActions([&] { (void)prepare(p, targets, bad, original); }, "multisampled geometry target accepted");
    p.m_pendingDepthFormat = VK_FORMAT_D16_UNORM;
    rejectedNoActions([&] { (void)prepare(p, targets, view, original); }, "pending depth format accepted");
    p.m_pendingDepthFormat.reset();
    PostProcessPipeline otherOwner; auto otherView = viewFor(otherOwner, 0, 0);
    rejectedNoActions([&] { (void)prepare(p, otherOwner, otherView, original); }, "different target owner with equal generation accepted");
    sink = {}; const auto& refreshed = prepare(p, targets, view, original); execute(p, refreshed);
    check(sink.barriers == 0 && sink.updates == 0, "unchanged generation was re-primed or rebound");
    p.invalidateTemporalHistory();
    rejectedNoActions([&] { execute(p, refreshed); }, "invalidated refreshed packet recorded");
    sink = {}; const auto& afterInvalidation = prepare(p, targets, view, original); execute(p, afterInvalidation);
    check(sink.barriers == 1 && sink.updates == 1, "invalidated history was not re-primed and rebound");
    { ProceduralWorldPass slots; PostProcessPipeline t;
      auto view0 = viewFor(t, 0, 0), view1 = viewFor(t, 1, 0);
      const auto& retired = prepare(slots, t, view0, original, 0);
      const auto& stillLive = prepare(slots, t, view1, original, 1);
      slots.beginGeometryFrame(0);
      rejectedNoActions([&] { execute(slots, retired); }, "retired frame packet recorded");
      sink = {}; execute(slots, stillLive); check(sink.draws == 1, "retiring one frame disturbed another"); }
}

}
int main() { try { run(); std::printf("payload admission: %u checks passed\n", checks); }
    catch (const std::exception& e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; } }
