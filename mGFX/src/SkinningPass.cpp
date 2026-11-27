#include "SkinningPass.h"
#include "mgfx/pbr/SkinningUniformPacker.h"
#include "mgfx/vk/Common.h"

namespace mgfx {

using pbr::SkinningPushConstants;

SkinningPass::SkinningPass(vk::Context* ctx)
    : m_ctx(ctx) {
}

SkinningPass::~SkinningPass() {
    cleanup();
}

void SkinningPass::prepare(std::uint32_t framesInFlight) {
    m_setLayout = vk::DescriptorSetLayoutBuilder()
        .addBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT)
        .addBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT)
        .addBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT)
        .build(m_ctx->device().logical());

    vk::Pipeline::ComputeCreateInfo cci{};
    cci.computeShaderPath = "shaders/skinning.comp.spv";
    cci.setLayouts = { m_setLayout };
    cci.pushConstantSize = sizeof(SkinningPushConstants);
    cci.pushConstantStages = VK_SHADER_STAGE_COMPUTE_BIT;

    m_pipeline = std::make_unique<vk::Pipeline>(*m_ctx, cci);

    m_frameAllocators.resize(framesInFlight);
    m_allocatedSetsPerFrame.assign(framesInFlight, 0u);
    for (std::uint32_t i = 0; i < framesInFlight; ++i) {
        m_frameAllocators[i] = std::make_unique<vk::DescriptorAllocator>(*m_ctx, 1024, std::vector<VkDescriptorPoolSize>{
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3072}
        });
    }
}

void SkinningPass::resetPerFrame(std::uint32_t frameIndex) {
    m_currentFrame = frameIndex;
    if (frameIndex < m_frameAllocators.size() &&
        frameIndex < m_allocatedSetsPerFrame.size() &&
        m_allocatedSetsPerFrame[frameIndex] > 0u) {
        m_frameAllocators[frameIndex]->reset();
        m_allocatedSetsPerFrame[frameIndex] = 0u;
    }
}

void SkinningPass::cleanup() {
    auto dev = m_ctx->device().logical();
    if (m_setLayout) {
        vkDestroyDescriptorSetLayout(dev, m_setLayout, nullptr);
        m_setLayout = VK_NULL_HANDLE;
    }
    m_pipeline.reset();
    m_frameAllocators.clear();
    m_allocatedSetsPerFrame.clear();
}

void SkinningPass::execute(VkCommandBuffer cmd, const DispatchContext& ctx) {
    if (!m_pipeline) return;

    const std::uint32_t groupCount = pbr::computeSkinningDispatchGroups(ctx.vertexCount);
    if (groupCount == 0u) return;

    VkDescriptorSet set = m_frameAllocators[m_currentFrame]->allocate(m_setLayout);
    if (m_currentFrame < m_allocatedSetsPerFrame.size()) {
        ++m_allocatedSetsPerFrame[m_currentFrame];
    }

    VkDescriptorBufferInfo bInfo[3]{};
    bInfo[0].buffer = ctx.jointBuffer;
    bInfo[0].range = VK_WHOLE_SIZE;
    bInfo[1].buffer = ctx.inVertexBuffer;
    bInfo[1].range = VK_WHOLE_SIZE;
    bInfo[2].buffer = ctx.outVertexBuffer;
    bInfo[2].range = VK_WHOLE_SIZE;

    VkWriteDescriptorSet w[3]{};
    for (int i = 0; i < 3; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[i].pBufferInfo = &bInfo[i];
    }
    vkUpdateDescriptorSets(m_ctx->device().logical(), 3, w, 0, nullptr);

    const SkinningPushConstants pc = pbr::packSkinningPushConstants(
        ctx.vertexCount, ctx.jointOffset, ctx.inVertexOffset, ctx.outVertexOffset);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline->handle());
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline->layout(), 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, m_pipeline->layout(), VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(SkinningPushConstants), &pc);
    vkCmdDispatch(cmd, groupCount, 1, 1);
}

} // namespace mgfx
