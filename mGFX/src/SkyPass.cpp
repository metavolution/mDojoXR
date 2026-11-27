#include "SkyPass.h"
#include "FragmentOutputSpecialization.h"
#include "mgfx/PresentationPipelinePlan.h"
#include "mgfx/vk/ShaderVariant.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace mgfx {

SkyPass::SkyPass(vk::Context* ctx, const SkyPassConfig& cfg) : m_cfg(cfg) {
    if (!ctx || cfg.colorFormat == VK_FORMAT_UNDEFINED ||
        cfg.depthFormat == VK_FORMAT_UNDEFINED ||
        cfg.viewSetLayout == VK_NULL_HANDLE ||
        !isValidMsaaSampleCount(static_cast<std::uint32_t>(cfg.sampleCount)) ||
        (cfg.directOutput && !directPresentationColorFormat(cfg.colorFormat)) ||
        (!cfg.directOutput && (cfg.directTonemapCurve.has_value() || cfg.fragmentDensityMap))) {
        throw std::invalid_argument("SkyPass requires a complete construction contract");
    }

    const FragmentOutputSpecialization values(cfg.directTonemapCurve);
    const auto specialization = values.directInfo();
    vk::Pipeline::CreateInfo pci{};
    pci.vertexShaderPath     = "shaders/mobile/sky_quest.vert.spv";
    pci.fragmentShaderPath   = cfg.directOutput
        ? vk::shaderVariantPath("shaders/mobile/sky_quest.frag", {{"MGFX_SKY_DIRECT_OUTPUT", "1"}})
        : "shaders/mobile/sky_quest.frag.spv";
    pci.colorFormat          = cfg.colorFormat;
    pci.depthFormat          = cfg.depthFormat;
    pci.rasterizationSamples = cfg.sampleCount;
    pci.fragmentDensityMapAttachment = cfg.fragmentDensityMap;
    pci.viewMask             = cfg.viewMask;
    pci.depthTest            = true;
    // Draw only untouched depth. A magic near-1 sky depth would overwrite
    // legitimate far-clamped objects rendered earlier in the same scope.
    pci.depthCompareOp       = VK_COMPARE_OP_EQUAL;
    pci.depthWrite           = false;
    pci.alphaBlend           = false;
    pci.vertexInput          = vk::noVertexInput();
    pci.cullMode             = VK_CULL_MODE_NONE;
    pci.frontFace            = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    pci.pushConstantSize     = 0;
    pci.setLayouts           = { cfg.viewSetLayout };
    pci.sharedLayout         = cfg.sharedLayout;
    pci.fragmentSpecializationInfo = cfg.directOutput ? &specialization : nullptr;
    // Capture the exact create-info paths before creating the native pipeline.
    // Publish the count only with a successfully constructed owner.
    CommittedShaderArtifacts artifacts{};
    artifacts.paths = {pci.vertexShaderPath, pci.fragmentShaderPath};
    std::sort(artifacts.paths.begin(), artifacts.paths.end());
    artifacts.paths.erase(std::unique(artifacts.paths.begin(), artifacts.paths.end()),
                          artifacts.paths.end());
    auto pipeline = std::make_unique<vk::Pipeline>(*ctx, pci);
    artifacts.pipelineCount = 1;
    m_shaderArtifacts = std::move(artifacts);
    m_pipeline = std::move(pipeline);
}

CommittedShaderArtifacts SkyPass::shaderArtifacts() const {
    return m_shaderArtifacts;
}

void SkyPass::record(VkCommandBuffer cmd, VkDescriptorSet viewSet,
                     VkExtent2D extent, VkOffset2D offset, bool setViewport,
                     VkDescriptorSet* boundViewSet) const {
    m_pipeline->bind(cmd);
    if (setViewport) vk::Pipeline::setViewportAndScissor(cmd, extent, offset);
    if (!boundViewSet || *boundViewSet != viewSet) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline->layout(),
                                0, 1, &viewSet, 0, nullptr);
        if (boundViewSet) *boundViewSet = viewSet;
    }
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

}  // namespace mgfx
