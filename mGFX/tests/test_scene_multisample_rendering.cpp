#include <vulkan/vulkan.h>

#include <iostream>
#include <stdexcept>

namespace {
enum class OpaqueDrawPhase { Early, Late };
struct Target { VkImageView view = VK_NULL_HANDLE; };
struct View {
    struct Targets {
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_4_BIT;
        Target color, colorResolve, depth, hzbDepth, normal, velocity, translucentDepth;
        bool postReadsDepth = false;
        VkSampleCountFlagBits translucentSamples = VK_SAMPLE_COUNT_4_BIT;
    } sceneTargets;
};
struct Plan {
    bool hasGenericCullingDraws = false;
    bool translucentEnabled = false;
    bool writeNormalGBuffer = false;
    bool writeVelocityBuffer = false;
    struct { VkDescriptorSet descriptorSet = VK_NULL_HANDLE; } proceduralPayload;
    struct { bool valid() const { return false; } } environmentVolumePayload;
    bool refractionEnabled = false;
};
struct OptionalPlan { bool variableRateShading = false, contactShadows = false; };
struct Capture { VkRenderingAttachmentInfo color, depth; };

Capture capture(const View& view, const Plan& plan, bool isTranslucent,
                OpaqueDrawPhase phase, bool fuseTranslucent) {
    const VkExtent2D renderExtent{128, 128};
    const VkOffset2D renderOffset{0, 0};
    const OptionalPlan m_optionalPassPlan{};
#include "setup.h"
    return {*ri.pColorAttachments, *ri.pDepthAttachment};
}
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
VkImageView imageView(std::uintptr_t value) { return reinterpret_cast<VkImageView>(value); }
}

int main() {
    try {
        View view{};
        view.sceneTargets.color.view = imageView(1);
        view.sceneTargets.colorResolve.view = imageView(2);
        view.sceneTargets.depth.view = imageView(3);
        view.sceneTargets.hzbDepth.view = imageView(4);
        view.sceneTargets.translucentDepth.view = imageView(5);
        Plan plan{};
        plan.hasGenericCullingDraws = true;
        plan.translucentEnabled = true;
        auto early = capture(view, plan, false, OpaqueDrawPhase::Early, false);
        require(early.color.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR &&
                early.color.storeOp == VK_ATTACHMENT_STORE_OP_STORE &&
                early.color.resolveMode == VK_RESOLVE_MODE_NONE &&
                early.depth.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR &&
                early.depth.storeOp == VK_ATTACHMENT_STORE_OP_STORE &&
                early.depth.resolveMode == VK_RESOLVE_MODE_MAX_BIT &&
                early.depth.resolveImageView == view.sceneTargets.hzbDepth.view &&
                early.depth.clearValue.depthStencil.depth == 1.0f,
                "early scope must retain raster attachments and MAX-resolve depth");
        auto late = capture(view, plan, false, OpaqueDrawPhase::Late, false);
        require(late.color.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD &&
                late.color.storeOp == VK_ATTACHMENT_STORE_OP_STORE &&
                late.color.resolveMode == VK_RESOLVE_MODE_NONE &&
                late.depth.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD &&
                late.depth.storeOp == VK_ATTACHMENT_STORE_OP_STORE &&
                late.depth.resolveMode == VK_RESOLVE_MODE_NONE,
                "late scope must retain raster attachments for translucency");
        auto translucent = capture(view, plan, true, OpaqueDrawPhase::Early, false);
        require(translucent.color.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD &&
                translucent.color.resolveMode == VK_RESOLVE_MODE_AVERAGE_BIT &&
                translucent.color.resolveImageView == view.sceneTargets.colorResolve.view &&
                translucent.depth.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD &&
                translucent.depth.imageLayout == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
                "translucent scope must load raster and resolve final color");
        plan.translucentEnabled = false;
        late = capture(view, plan, false, OpaqueDrawPhase::Late, false);
        require(late.color.resolveMode == VK_RESOLVE_MODE_AVERAGE_BIT &&
                late.color.resolveImageView == view.sceneTargets.colorResolve.view,
                "last opaque scope must resolve without translucency");
        plan.hasGenericCullingDraws = false;
        plan.translucentEnabled = true;
        early = capture(view, plan, false, OpaqueDrawPhase::Early, true);
        require(early.color.resolveMode == VK_RESOLVE_MODE_AVERAGE_BIT &&
                early.depth.resolveMode == VK_RESOLVE_MODE_NONE,
                "fused scope must resolve color without HZB work");
        view.sceneTargets.samples = VK_SAMPLE_COUNT_1_BIT;
        plan.hasGenericCullingDraws = true;
        early = capture(view, plan, false, OpaqueDrawPhase::Early, false);
        require(early.color.resolveMode == VK_RESOLVE_MODE_NONE &&
                early.depth.resolveMode == VK_RESOLVE_MODE_NONE &&
                early.depth.storeOp == VK_ATTACHMENT_STORE_OP_STORE,
                "single-sample early scope must preserve depth without resolves");
        std::cout << "PASS 6 production rendering attachment setups; no GPU submission\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL " << e.what() << '\n';
        return 1;
    }
}
