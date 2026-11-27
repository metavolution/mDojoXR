// src/AutoExposurePass.cpp
#include "AutoExposurePass.h"
#include "mgfx/pbr/AutoExposureUniformPacker.h"
#include "mgfx/vk/Common.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace mgfx {

using PushConstants = pbr::AutoExposurePushConstants;

namespace {

void memoryBarrier(VkCommandBuffer cmd, VkPipelineStageFlags2 srcStage,
                   VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage,
                   VkAccessFlags2 dstAccess) {
    VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    barrier.srcStageMask = srcStage;
    barrier.srcAccessMask = srcAccess;
    barrier.dstStageMask = dstStage;
    barrier.dstAccessMask = dstAccess;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dependency);
}

constexpr VkPipelineStageFlags2 kPriorSlotStages = VK_PIPELINE_STAGE_2_TRANSFER_BIT |
    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
constexpr VkAccessFlags2 kPriorSlotAccess = VK_ACCESS_2_TRANSFER_READ_BIT |
    VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
constexpr VkAccessFlags2 kComputeReadWrite = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
constexpr VkAccessFlags2 kTransferReadWrite = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;

} // namespace

AutoExposurePass::AutoExposurePass(vk::Context* ctx, vk::DescriptorAllocator* descAlloc, std::uint32_t framesInFlight)
    : m_ctx(ctx), m_descAlloc(descAlloc), m_framesInFlight(framesInFlight) {}

AutoExposurePass::~AutoExposurePass() {
    cleanup();
}

void AutoExposurePass::prepare() {
    // Never overwrite a live or partially built owner; cleanup reclaims its
    // descriptor sets and resources.
    if (m_preparationAttempted)
        throw std::logic_error("AutoExposurePass: preparation requires a new owner");
    m_preparationAttempted = true;
    auto dev = m_ctx->device().logical();

    m_setLayout = vk::DescriptorSetLayoutBuilder()
        .addBinding(0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_COMPUTE_BIT)
        .addBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT)
        .addBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT)
        .build(dev);

    VkSamplerCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = VK_FILTER_LINEAR;
    si.minFilter = VK_FILTER_LINEAR;
    si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler = VK_NULL_HANDLE;
    const VkResult result = vkCreateSampler(dev, &si, nullptr, &sampler);
    if (result != VK_SUCCESS)
        throw vk::VulkanError("AutoExposurePass: vkCreateSampler failed", result);
    // Only a successfully created native handle becomes owned by the pass.
    m_defaultSampler = sampler;

    vk::Pipeline::ComputeCreateInfo cciHistogram{};
    cciHistogram.computeShaderPath = "shaders/exposure_histogram.comp.spv";
    cciHistogram.pushConstantSize = sizeof(PushConstants);
    cciHistogram.pushConstantStages = VK_SHADER_STAGE_COMPUTE_BIT;
    cciHistogram.setLayouts = { m_setLayout };
    m_histogramPipeline = std::make_unique<vk::Pipeline>(*m_ctx, cciHistogram);

    vk::Pipeline::ComputeCreateInfo cciAverage{};
    cciAverage.computeShaderPath = "shaders/exposure_average.comp.spv";
    cciAverage.pushConstantSize = sizeof(PushConstants);
    cciAverage.pushConstantStages = VK_SHADER_STAGE_COMPUTE_BIT;
    cciAverage.setLayouts = { m_setLayout };
    m_averagePipeline = std::make_unique<vk::Pipeline>(*m_ctx, cciAverage);

    CommittedShaderArtifacts artifacts{};
    artifacts.pipelineCount = 2;
    artifacts.paths = {cciHistogram.computeShaderPath, cciAverage.computeShaderPath};
    std::sort(artifacts.paths.begin(), artifacts.paths.end());
    artifacts.paths.erase(std::unique(artifacts.paths.begin(), artifacts.paths.end()), artifacts.paths.end());

    const std::uint32_t totalSets = m_framesInFlight * PresentationResourceKey::kMaxViews;
    m_histogramBuffers.resize(m_framesInFlight);
    m_exposureBuffers.resize(m_framesInFlight);
    m_exposureSlotNeutral.assign(m_framesInFlight, 1U);
    m_pendingNeutralFill.assign(m_framesInFlight, 0U);
    m_descriptorSets.resize(totalSets);
    m_boundDescriptors.assign(totalSets, DescriptorBindingState{});

    // One queue-ordered history feeds every frame slot. The slot buffers stay
    // separate so in-flight composition reads retain their own exposure.
    m_exposureHistory = std::make_unique<vk::Buffer>(
        *m_ctx, sizeof(float),
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        vk::BufferLocation::DeviceLocal);
    const float kNeutralExposure = 1.0f;
    m_exposureHistory->uploadStaged(&kNeutralExposure, sizeof(kNeutralExposure));

    for (std::uint32_t frameIdx = 0; frameIdx < m_framesInFlight; ++frameIdx) {
        // 256 uint bins
        m_histogramBuffers[frameIdx] = std::make_unique<vk::Buffer>(
            *m_ctx,
            256 * sizeof(std::uint32_t),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            vk::BufferLocation::DeviceLocal
        );

        // 1 float exposure value (adapted)
        m_exposureBuffers[frameIdx] = std::make_unique<vk::Buffer>(
            *m_ctx,
            sizeof(float),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            vk::BufferLocation::DeviceLocal
        );

        m_exposureBuffers[frameIdx]->uploadStaged(&kNeutralExposure, sizeof(float));

        const std::uint32_t zeroBins[256]{};
        m_histogramBuffers[frameIdx]->uploadStaged(zeroBins, sizeof(zeroBins));

        for (std::uint32_t viewSlot = 0; viewSlot < PresentationResourceKey::kMaxViews; ++viewSlot) {
            const std::size_t setIdx = key(frameIdx, viewSlot);
            m_descriptorSets[setIdx] = m_descAlloc->allocateOwned(m_setLayout);

            VkDescriptorBufferInfo biHist{};
            biHist.buffer = m_histogramBuffers[frameIdx]->handle();
            biHist.offset = 0;
            biHist.range = VK_WHOLE_SIZE;

            VkDescriptorBufferInfo biExp{};
            biExp.buffer = m_exposureBuffers[frameIdx]->handle();
            biExp.offset = 0;
            biExp.range = VK_WHOLE_SIZE;

            VkWriteDescriptorSet w[2]{};
            w[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[0].dstSet = m_descriptorSets[setIdx].get();
            w[0].dstBinding = 1;
            w[0].descriptorCount = 1;
            w[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[0].pBufferInfo = &biHist;

            w[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[1].dstSet = m_descriptorSets[setIdx].get();
            w[1].dstBinding = 2;
            w[1].descriptorCount = 1;
            w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[1].pBufferInfo = &biExp;

            vkUpdateDescriptorSets(dev, 2, w, 0, nullptr);
        }
    }
    // Publish only after both pipelines, all slot buffers and all descriptor
    // sets have been prepared. Failure leaves the owner unavailable.
    m_shaderArtifacts = std::move(artifacts);
    m_prepared = true;
}

void AutoExposurePass::cleanup() {
    m_prepared = false;
    m_shaderArtifacts = {};
    m_preparationAttempted = true;
    auto dev = m_ctx->device().logical();
    m_descriptorSets.clear();
    m_boundDescriptors.clear();
    if (m_defaultSampler) {
        vkDestroySampler(dev, m_defaultSampler, nullptr);
        m_defaultSampler = VK_NULL_HANDLE;
    }
    if (m_setLayout) {
        vkDestroyDescriptorSetLayout(dev, m_setLayout, nullptr);
        m_setLayout = VK_NULL_HANDLE;
    }
    m_histogramPipeline.reset();
    m_averagePipeline.reset();
    m_histogramBuffers.clear();
    m_exposureBuffers.clear();
    m_exposureHistory.reset();
    m_exposureSlotNeutral.clear();
    m_pendingNeutralFill.clear();
}

CommittedShaderArtifacts AutoExposurePass::shaderArtifacts() const {
    return m_shaderArtifacts;
}

void AutoExposurePass::execute(const vk::FrameContext& fc) {
    (void)fc;
}

void AutoExposurePass::validate(std::vector<std::string>& /*failures*/) const {}

void AutoExposurePass::initialize(VkImageView defaultHdrView) {
    prepare();
    if (defaultHdrView != VK_NULL_HANDLE) {
        updateSceneColor(defaultHdrView);
    }
}

void AutoExposurePass::updateSceneColor(VkImageView hdrView) {
    if (!hdrView || !m_ctx) return;
    VkSampler sampler = m_defaultSampler;
    for (std::uint32_t fi = 0; fi < m_framesInFlight; ++fi) {
        for (std::uint32_t vs = 0; vs < PresentationResourceKey::kMaxViews; ++vs) {
            updateDescriptors(fi, vs, hdrView, sampler);
        }
    }
}

void AutoExposurePass::rebindHdrInput(std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView hdrView, VkSampler hdrSampler) {
    updateDescriptors(frameIndex, viewSlot, hdrView, hdrSampler);
}

void AutoExposurePass::rebindHdrInput(VkImageView hdrView) {
    updateSceneColor(hdrView);
}

bool AutoExposurePass::readbackAvailable() const noexcept {
    return m_prepared && !m_exposureBuffers.empty();
}

void AutoExposurePass::refreshPresentationResources() noexcept {
    // Presentation resource refresh hook
}

void AutoExposurePass::recordCompute(VkCommandBuffer cmd, std::uint32_t frameIndex, float timeDelta,
                                     VkExtent2D hdrExtent, bool enabled, float minLogLum, float maxLogLum,
                                     float adaptationSpeed, std::optional<float> brightenSpeed,
                                     std::optional<float> darkenSpeed, pbr::AutoExposureGainRange gainRange) {
    execute(cmd, frameIndex, timeDelta, hdrExtent, enabled, minLogLum, maxLogLum,
            adaptationSpeed, brightenSpeed, darkenSpeed, gainRange);
}

void AutoExposurePass::updateDescriptors(std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView hdrView, VkSampler hdrSampler) noexcept {
    // This is a no-throw descriptor publication seam. A partially prepared or
    // retired owner has no usable descriptor generation, and key() would throw
    // for an invalid slot. Leave the last valid binding untouched in either case.
    if (!m_prepared || frameIndex >= m_framesInFlight ||
        viewSlot >= PresentationResourceKey::kMaxViews ||
        hdrView == VK_NULL_HANDLE || hdrSampler == VK_NULL_HANDLE) return;
    const std::size_t setIdx =
        static_cast<std::size_t>(frameIndex) * PresentationResourceKey::kMaxViews + viewSlot;
    if (setIdx >= m_descriptorSets.size() || setIdx >= m_boundDescriptors.size() ||
        !m_descriptorSets[setIdx]) return;
    const DescriptorBindingState desiredBinding{hdrView, hdrSampler};
    if (m_boundDescriptors[setIdx] == desiredBinding) {
        return;
    }
    auto dev = m_ctx->device().logical();

    VkDescriptorImageInfo iiHdr{};
    iiHdr.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    iiHdr.imageView = hdrView;
    iiHdr.sampler = hdrSampler;

    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = m_descriptorSets[setIdx].get();
    w.dstBinding = 0;
    w.dstArrayElement = 0;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &iiHdr;

    vkUpdateDescriptorSets(dev, 1, &w, 0, nullptr);
    m_boundDescriptors[setIdx] = desiredBinding;
}

void AutoExposurePass::updateDescriptors(std::uint32_t frameIndex, VkImageView hdrView, VkSampler hdrSampler) noexcept {
    updateDescriptors(frameIndex, 0, hdrView, hdrSampler);
}

bool AutoExposurePass::hasHdrDescriptor(std::uint32_t frameIndex, std::uint32_t viewSlot,
                                        VkImageView hdrView, VkSampler hdrSampler) const noexcept {
    if (!m_prepared || frameIndex >= m_framesInFlight ||
        viewSlot >= PresentationResourceKey::kMaxViews ||
        hdrView == VK_NULL_HANDLE || hdrSampler == VK_NULL_HANDLE) return false;
    const std::size_t setIdx =
        static_cast<std::size_t>(frameIndex) * PresentationResourceKey::kMaxViews + viewSlot;
    if (setIdx >= m_boundDescriptors.size()) return false;
    return m_boundDescriptors[setIdx] == DescriptorBindingState{hdrView, hdrSampler};
}

void AutoExposurePass::seedExposure(VkCommandBuffer cmd, std::uint32_t frameIndex) {
    auto* slot = getExposureBuffer(frameIndex);
    if (!m_prepared || !cmd || !m_exposureHistory || !slot ||
        !m_exposureHistory->handle() || !slot->handle()) return;
    // Recording can lose neutrality knowledge, but must never claim a GPU
    // history value from the CPU or publish an obsolete pending neutral fill.
    m_exposureSlotNeutral[frameIndex] = 0U;
    m_pendingNeutralFill[frameIndex] = 0U;
    VkBufferCopy region{};
    region.size = sizeof(float);
    vkCmdCopyBuffer(cmd, m_exposureHistory->handle(), slot->handle(), 1, &region);
}

void AutoExposurePass::publishExposure(VkCommandBuffer cmd, std::uint32_t frameIndex) {
    auto* slot = getExposureBuffer(frameIndex);
    if (!m_prepared || !cmd || !m_exposureHistory || !slot ||
        !m_exposureHistory->handle() || !slot->handle()) return;
    VkBufferCopy region{};
    region.size = sizeof(float);
    vkCmdCopyBuffer(cmd, slot->handle(), m_exposureHistory->handle(), 1, &region);
}

void AutoExposurePass::resetHistogram(VkCommandBuffer cmd, std::uint32_t frameIndex) {
    auto* histogram = getHistogramBuffer(frameIndex);
    if (!m_prepared || !cmd || !histogram || !histogram->handle()) return;
    vkCmdFillBuffer(cmd, histogram->handle(), 0, 256 * sizeof(std::uint32_t), 0);
}

void AutoExposurePass::recordHistogram(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot,
                                       VkExtent2D hdrExtent, const pbr::AutoExposurePushConstants& pc) {
    if (!m_prepared || !cmd || !m_histogramPipeline ||
        frameIndex >= m_histogramBuffers.size() || !m_histogramBuffers[frameIndex] ||
        !m_histogramBuffers[frameIndex]->handle() ||
        viewSlot >= PresentationResourceKey::kMaxViews) return;

    // Bind pipeline and descriptor set
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_histogramPipeline->handle());
    const std::size_t setIdx = key(frameIndex, viewSlot);
    const VkDescriptorSet descriptorSet = m_descriptorSets[setIdx].get();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_histogramPipeline->layout(), 0, 1, &descriptorSet, 0, nullptr);

    // Push constants
    vkCmdPushConstants(cmd, m_histogramPipeline->layout(), VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushConstants), &pc);

    // Dispatch: 16x16 local workgroups
    std::uint32_t groupsX, groupsY;
    pbr::computeAutoExposureHistogramGroups(hdrExtent.width, hdrExtent.height, groupsX, groupsY);
    vkCmdDispatch(cmd, groupsX, groupsY, 1);
}

void AutoExposurePass::recordAverage(VkCommandBuffer cmd, std::uint32_t frameIndex,
                                     const pbr::AutoExposurePushConstants& pc) {
    if (!m_prepared || !cmd || !m_averagePipeline ||
        frameIndex >= m_exposureBuffers.size() || !m_exposureBuffers[frameIndex] ||
        !m_exposureBuffers[frameIndex]->handle() ||
        frameIndex >= m_histogramBuffers.size() || !m_histogramBuffers[frameIndex] ||
        !m_histogramBuffers[frameIndex]->handle()) return;

    m_exposureSlotNeutral[frameIndex] = 0U;
    m_pendingNeutralFill[frameIndex] = 0U;
    // Bind pipeline and descriptor set (using view 0)
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_averagePipeline->handle());
    const std::size_t setIdx = key(frameIndex, 0);
    const VkDescriptorSet descriptorSet = m_descriptorSets[setIdx].get();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_averagePipeline->layout(), 0, 1, &descriptorSet, 0, nullptr);

    // Push constants
    vkCmdPushConstants(cmd, m_averagePipeline->layout(), VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushConstants), &pc);

    // Dispatch: 1 workgroup (256 threads) to process all 256 bins
    vkCmdDispatch(cmd, 1, 1, 1);
}

void AutoExposurePass::executeHistogram(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot,
                                        VkExtent2D hdrExtent, float minLogLum, float maxLogLum) {
    const auto pc = pbr::packAutoExposurePushConstants(minLogLum, maxLogLum, 0.0f);
    recordHistogram(cmd, frameIndex, viewSlot, hdrExtent, pc);
}

void AutoExposurePass::executeAverage(VkCommandBuffer cmd, std::uint32_t frameIndex, float timeDelta, float minLogLum, float maxLogLum, float adaptationSpeed,
                                      std::optional<float> brightenSpeed, std::optional<float> darkenSpeed,
                                      pbr::AutoExposureGainRange gainRange) {
    const auto pc = pbr::packAutoExposurePushConstants(
        minLogLum, maxLogLum, timeDelta, adaptationSpeed, brightenSpeed, darkenSpeed, gainRange);
    recordAverage(cmd, frameIndex, pc);
}

void AutoExposurePass::executeNeutral(VkCommandBuffer cmd, std::uint32_t frameIndex) {
    // vkCmdFillBuffer writes a 32-bit repeated pattern. 0x3f800000 is the IEEE
    // 754 encoding of 1.0f, the multiplicative identity used by post.frag.
    // Keeping this operation on the GPU avoids CPU mapping/readback and makes
    // an auto-exposure disable take effect in the very frame it is observed.
    if (!m_prepared || !cmd || frameIndex >= m_exposureBuffers.size() ||
        !m_exposureBuffers[frameIndex] || !m_exposureBuffers[frameIndex]->handle()) return;
    memoryBarrier(cmd, kPriorSlotStages, kPriorSlotAccess,
                  VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    vkCmdFillBuffer(cmd, m_exposureBuffers[frameIndex]->handle(), 0,
                    sizeof(float), 0x3f800000u);
    if (frameIndex < m_pendingNeutralFill.size()) {
        m_pendingNeutralFill[frameIndex] = 1U;
    }
}

void AutoExposurePass::settleFrame(std::uint32_t frameIndex, bool accepted) noexcept {
    if (frameIndex < m_pendingNeutralFill.size() && m_pendingNeutralFill[frameIndex] != 0U) {
        if (accepted && frameIndex < m_exposureSlotNeutral.size()) {
            m_exposureSlotNeutral[frameIndex] = 1U;
        }
        m_pendingNeutralFill[frameIndex] = 0U;
    }
}

void AutoExposurePass::execute(VkCommandBuffer cmd, std::uint32_t frameIndex, float timeDelta, VkExtent2D hdrExtent, bool enabled, float minLogLum, float maxLogLum, float adaptationSpeed,
                               std::optional<float> brightenSpeed, std::optional<float> darkenSpeed,
                               pbr::AutoExposureGainRange gainRange) {
    auto* slot = getExposureBuffer(frameIndex);
    if (!m_prepared || !cmd || !slot || !slot->handle()) return;
    if (!enabled) {
        executeNeutral(cmd, frameIndex);
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
        return;
    }
    auto* histogram = getHistogramBuffer(frameIndex);
    if (!m_exposureHistory || !m_exposureHistory->handle() ||
        !histogram || !histogram->handle() || !m_histogramPipeline || !m_averagePipeline) return;

    const auto pc = pbr::packAutoExposurePushConstants(
        minLogLum, maxLogLum, timeDelta, adaptationSpeed, brightenSpeed, darkenSpeed, gainRange);

    // The direct adapter assumes ordered submissions on the same graphics
    // queue. Include previous slot, histogram and shared-history accesses,
    // including earlier submissions, before resetting and seeding this frame.
    memoryBarrier(cmd, kPriorSlotStages, kPriorSlotAccess,
                  VK_PIPELINE_STAGE_2_TRANSFER_BIT, kTransferReadWrite);
    seedExposure(cmd, frameIndex);
    resetHistogram(cmd, frameIndex);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, kComputeReadWrite);
    recordHistogram(cmd, frameIndex, 0, hdrExtent, pc);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, kComputeReadWrite,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, kComputeReadWrite);
    recordAverage(cmd, frameIndex, pc);
    // Wait for the history seed read as well as the reduction write before
    // copying the slot back into the shared history.
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_TRANSFER_BIT, kTransferReadWrite);
    publishExposure(cmd, frameIndex);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
}

} // namespace mgfx
