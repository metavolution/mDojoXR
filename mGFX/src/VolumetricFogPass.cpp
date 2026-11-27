#include "VolumetricFogPass.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/BarrierHelper.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/pbr/VolumetricFogUniformPacker.h"
#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace mgfx {

VolumetricFogPass::VolumetricFogPass(vk::Context* ctx) : m_ctx(ctx) {
    if (!m_ctx) {
        throw std::invalid_argument("VolumetricFogPass requires a context");
    }
}

VolumetricFogPass::~VolumetricFogPass() {
    m_shaderArtifacts = {};
    auto dev = m_ctx->device().logical();
    if (m_sampler) { vkDestroySampler(dev, m_sampler, nullptr); m_sampler = VK_NULL_HANDLE; }
    m_injectPipeline.reset();
    m_accumPipeline.reset();
    if (m_setLayout) { vkDestroyDescriptorSetLayout(dev, m_setLayout, nullptr); m_setLayout = VK_NULL_HANDLE; }
    if (m_descPool) { vkDestroyDescriptorPool(dev, m_descPool, nullptr); m_descPool = VK_NULL_HANDLE; }
    for (auto& t : m_injectTargets) cleanTarget(t);
    for (auto& t : m_accumTargets) cleanTarget(t);
}

void VolumetricFogPass::allocImage3D(Target& t, VkFormat fmt, VkImageUsageFlags usage, VkExtent3D extent) {
    auto dev = m_ctx->device().logical();
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_3D;
    ici.format = fmt;
    ici.extent = extent;
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    
    VK_CHECK(vkCreateImage(dev, &ici, nullptr, &t.image));

    VkMemoryRequirements memReq;
    vkGetImageMemoryRequirements(dev, t.image, &memReq);

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = memReq.size;
    mai.memoryTypeIndex = vk::findMemoryType(m_ctx->device().memoryProps(), memReq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    VK_CHECK(m_ctx->allocateMemory(&mai, nullptr, &t.memory));
    VK_CHECK(vkBindImageMemory(dev, t.image, t.memory, 0));

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = t.image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_3D;
    ivci.format = fmt;
    ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    ivci.subresourceRange.baseMipLevel = 0;
    ivci.subresourceRange.levelCount = 1;
    ivci.subresourceRange.baseArrayLayer = 0;
    ivci.subresourceRange.layerCount = 1;
    VK_CHECK(vkCreateImageView(dev, &ivci, nullptr, &t.view));
}

void VolumetricFogPass::cleanTarget(Target& t) {
    auto dev = m_ctx->device().logical();
    if (t.view)   { vkDestroyImageView(dev, t.view, nullptr);  t.view   = VK_NULL_HANDLE; }
    if (t.image)  { vkDestroyImage(dev, t.image, nullptr);     t.image  = VK_NULL_HANDLE; }
    if (t.memory) { m_ctx->freeMemory(t.memory);               t.memory = VK_NULL_HANDLE; }
}

void VolumetricFogPass::initialize(VkDescriptorSetLayout viewLayout, std::uint32_t framesInFlight) {
    if (viewLayout == VK_NULL_HANDLE || framesInFlight == 0) {
        throw std::invalid_argument("VolumetricFogPass requires a complete generation contract");
    }
    if (m_initialized || m_sampler || m_setLayout || m_descPool || !m_injectTargets.empty()) {
        throw std::logic_error("VolumetricFogPass generation initialization is one-shot");
    }
    // Each frame/view lane needs one set and two storage-image descriptors.
    // Widen before multiplication so Vulkan's uint32_t pool counts cannot wrap.
    const std::uint64_t resourceCount =
        static_cast<std::uint64_t>(framesInFlight) * PresentationResourceKey::kMaxViews;
    if (resourceCount > std::numeric_limits<std::uint32_t>::max() / 2u) {
        throw std::invalid_argument("VolumetricFogPass descriptor demand exceeds native counts");
    }
    const auto count = static_cast<std::uint32_t>(resourceCount);
    auto dev = m_ctx->device().logical();

    {
        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = VK_FILTER_LINEAR;
        sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VK_CHECK(vkCreateSampler(dev, &sci, nullptr, &m_sampler));
    }

    m_framesInFlight = framesInFlight;
    m_injectTargets.resize(count); m_accumTargets.resize(count);
    m_descriptorSets.assign(count, VK_NULL_HANDLE);
    for (std::uint32_t i = 0; i < count; ++i) {
        allocImage3D(m_injectTargets[i], VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, m_gridExtent);
        allocImage3D(m_accumTargets[i], VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, m_gridExtent);
    }

    {
        std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
        // inject write target
        bindings[0].binding = 0;
        bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        bindings[0].descriptorCount = 1;
        bindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        // accum write target
        bindings[1].binding = 1;
        bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        bindings[1].descriptorCount = 1;
        bindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

        VkDescriptorSetLayoutCreateInfo lci{};
        lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        lci.bindingCount = static_cast<uint32_t>(bindings.size());
        lci.pBindings = bindings.data();
        VK_CHECK(vkCreateDescriptorSetLayout(dev, &lci, nullptr, &m_setLayout));
    }

    {
        VkDescriptorPoolSize poolSizes[] = {
            { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, count * 2 }
        };
        VkDescriptorPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = poolSizes;
        poolInfo.maxSets = count;
        VK_CHECK(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &m_descPool));

        VkDescriptorSetAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocInfo.descriptorPool = m_descPool;
        std::vector<VkDescriptorSetLayout> layouts(count, m_setLayout);
        allocInfo.descriptorSetCount = count; allocInfo.pSetLayouts = layouts.data();
        VK_CHECK(vkAllocateDescriptorSets(dev, &allocInfo, m_descriptorSets.data()));
    }

    // These views live with this owner. Publishing once avoids descriptor
    // mutation during graph playback; only image contents/layouts vary by frame.
    for (std::uint32_t i = 0; i < count; ++i) {
        const VkDescriptorImageInfo images[] = {
            {VK_NULL_HANDLE, m_injectTargets[i].view, VK_IMAGE_LAYOUT_GENERAL},
            {VK_NULL_HANDLE, m_accumTargets[i].view, VK_IMAGE_LAYOUT_GENERAL}
        };
        std::array<VkWriteDescriptorSet, 2> writes{};
        for (std::uint32_t binding = 0; binding < writes.size(); ++binding) {
            writes[binding].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[binding].dstSet = m_descriptorSets[i];
            writes[binding].dstBinding = binding;
            writes[binding].descriptorCount = 1;
            writes[binding].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            writes[binding].pImageInfo = &images[binding];
        }
        vkUpdateDescriptorSets(dev, static_cast<std::uint32_t>(writes.size()),
                               writes.data(), 0, nullptr);
    }

    CommittedShaderArtifacts artifacts;
    {
        vk::Pipeline::ComputeCreateInfo cpci{};
        cpci.computeShaderPath = "shaders/volumetric_fog_inject.comp.spv";
        cpci.pushConstantSize = sizeof(FogClusterDomain);
        cpci.pushConstantStages = VK_SHADER_STAGE_COMPUTE_BIT;
        // It needs View set (0) for lights/clusters and our own set (1) for images
        cpci.setLayouts = { viewLayout, m_setLayout };
        m_injectPipeline = std::make_unique<vk::Pipeline>(*m_ctx, cpci);
        artifacts.paths.push_back(cpci.computeShaderPath);
    }

    {
        vk::Pipeline::ComputeCreateInfo cpci{};
        cpci.computeShaderPath = "shaders/volumetric_fog_accum.comp.spv";
        cpci.setLayouts = { viewLayout, m_setLayout };
        m_accumPipeline = std::make_unique<vk::Pipeline>(*m_ctx, cpci);
        artifacts.paths.push_back(cpci.computeShaderPath);
    }
    std::sort(artifacts.paths.begin(), artifacts.paths.end());
    artifacts.paths.erase(std::unique(artifacts.paths.begin(), artifacts.paths.end()), artifacts.paths.end());
    artifacts.pipelineCount = 2;
    static_assert(std::is_nothrow_move_assignable_v<CommittedShaderArtifacts>);
    m_shaderArtifacts = std::move(artifacts);
    m_initialized = true;
}

CommittedShaderArtifacts VolumetricFogPass::shaderArtifacts() const {
    return m_shaderArtifacts;
}

std::size_t VolumetricFogPass::resourceIndex(PresentationResourceKey key) const {
    if (!m_initialized) {
        throw std::logic_error("VolumetricFogPass generation is not initialized");
    }
    return key.index(m_framesInFlight);
}

void VolumetricFogPass::execute(VkCommandBuffer cmd, PresentationResourceKey key,
                                VkDescriptorSet viewSet, FogClusterDomain clusterDomain) const {
    if (!ready(key) || !viewSet || !clusterDomain.valid()) {
        throw std::invalid_argument("VolumetricFogPass: invalid view resources or cluster domain");
    }
    const std::size_t currentIdx = resourceIndex(key);

    // m_accumTargets[currentIdx].image is transitioned to VK_IMAGE_LAYOUT_GENERAL
    // by RenderGraph before this pass executes (or by the 3-arg execute wrapper).
    // Only the pass-private m_injectTargets[currentIdx].image needs an explicit
    // UNDEFINED -> GENERAL transition here.
    VkImageMemoryBarrier2 barrierInjectInit{};
    barrierInjectInit.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrierInjectInit.pNext = nullptr;
    barrierInjectInit.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrierInjectInit.srcAccessMask = 0;
    barrierInjectInit.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrierInjectInit.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
    barrierInjectInit.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrierInjectInit.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrierInjectInit.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrierInjectInit.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrierInjectInit.image = m_injectTargets[currentIdx].image;
    barrierInjectInit.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vk::cmdImageMemoryBarrier(cmd, barrierInjectInit);

    // 1. Inject (Scattering / Extinction)
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_injectPipeline->handle());
    VkDescriptorSet sets[2] = { viewSet, m_descriptorSets[currentIdx] };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_injectPipeline->layout(), 0, 2, sets, 0, nullptr);
    vkCmdPushConstants(cmd, m_injectPipeline->layout(), VK_SHADER_STAGE_COMPUTE_BIT,
                       0, sizeof(clusterDomain), &clusterDomain);
    const auto injectGroups = pbr::computeVolumetricFogInjectGroups(
        m_gridExtent.width, m_gridExtent.height, m_gridExtent.depth);
    vkCmdDispatch(cmd, injectGroups.groupCountX, injectGroups.groupCountY, injectGroups.groupCountZ);

    // Image-specific barrier on m_injectTargets[currentIdx].image between
    // inject (storage write) and accum (storage read), avoiding a full-GPU
    // global compute memory barrier.
    VkImageMemoryBarrier2 barrierInjectToAccum{};
    barrierInjectToAccum.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrierInjectToAccum.pNext = nullptr;
    barrierInjectToAccum.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrierInjectToAccum.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
    barrierInjectToAccum.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrierInjectToAccum.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT;
    barrierInjectToAccum.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrierInjectToAccum.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrierInjectToAccum.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrierInjectToAccum.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrierInjectToAccum.image = m_injectTargets[currentIdx].image;
    barrierInjectToAccum.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vk::cmdImageMemoryBarrier(cmd, barrierInjectToAccum);

    // 2. Accumulate (Raymarch from Z=0 to Z=63)
    // Accumulation operates strictly along Z, so we dispatch over X,Y.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_accumPipeline->handle());
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_accumPipeline->layout(), 0, 2, sets, 0, nullptr);
    const auto accumGroups = pbr::computeVolumetricFogAccumGroups(
        m_gridExtent.width, m_gridExtent.height);
    vkCmdDispatch(cmd, accumGroups.groupCountX, accumGroups.groupCountY, accumGroups.groupCountZ);
}

void VolumetricFogPass::execute(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot,
                                VkDescriptorSet viewSet, FogClusterDomain clusterDomain) const {
    execute(cmd, PresentationResourceKey{frameIndex, viewSlot}, viewSet, clusterDomain);
}

void VolumetricFogPass::execute(VkCommandBuffer cmd, PresentationResourceKey key,
                                VkDescriptorSet viewSet) const {
    const std::size_t currentIdx = resourceIndex(key);
    if (viewSet == VK_NULL_HANDLE) {
        throw std::invalid_argument("VolumetricFogPass requires the current view descriptor set");
    }

    VkImageMemoryBarrier2 barrierAccumInit{};
    barrierAccumInit.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrierAccumInit.pNext = nullptr;
    barrierAccumInit.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    barrierAccumInit.srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
    barrierAccumInit.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrierAccumInit.dstAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
    barrierAccumInit.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrierAccumInit.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrierAccumInit.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrierAccumInit.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrierAccumInit.image = m_accumTargets[currentIdx].image;
    barrierAccumInit.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vk::cmdImageMemoryBarrier(cmd, barrierAccumInit);

    execute(cmd, key, viewSet, FogClusterDomain{});

    // Transition accum to READ_ONLY for the fragment/post shader
    VkImageMemoryBarrier2 barrierRead{};
    barrierRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrierRead.pNext = nullptr;
    barrierRead.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrierRead.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
    barrierRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    barrierRead.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
    barrierRead.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrierRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrierRead.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrierRead.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrierRead.image = m_accumTargets[currentIdx].image;
    barrierRead.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    
    vk::cmdImageMemoryBarrier(cmd, barrierRead);
}

} // namespace mgfx
