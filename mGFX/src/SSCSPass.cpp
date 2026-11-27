#include "SSCSPass.h"
#include "mgfx/vk/Common.h"
#include "vk/ColdGraphicsCommands.h"
#include <array>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace mgfx {

SSCSPass::SSCSPass(vk::Context* ctx) : m_ctx(ctx) {}

SSCSPass::~SSCSPass() {
    m_shaderArtifacts = {};
    auto dev = m_ctx->device().logical();
    if (m_sampler) { vkDestroySampler(dev, m_sampler, nullptr); m_sampler = VK_NULL_HANDLE; }
    m_pipeline.reset();
    if (m_setLayout) { vkDestroyDescriptorSetLayout(dev, m_setLayout, nullptr); m_setLayout = VK_NULL_HANDLE; }
    if (m_descPool) { vkDestroyDescriptorPool(dev, m_descPool, nullptr); m_descPool = VK_NULL_HANDLE; }
    for (auto& t : m_targets) cleanTarget(t);
    m_depthBindings.clear();
}

void SSCSPass::allocImage(Target& t, VkFormat fmt, VkImageUsageFlags usage, VkExtent2D extent) {
    auto dev = m_ctx->device().logical();
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = fmt;
    ici.extent = { extent.width, extent.height, 1 };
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
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = fmt;
    ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    ivci.subresourceRange.baseMipLevel = 0;
    ivci.subresourceRange.levelCount = 1;
    ivci.subresourceRange.baseArrayLayer = 0;
    ivci.subresourceRange.layerCount = 1;
    VK_CHECK(vkCreateImageView(dev, &ivci, nullptr, &t.view));
}

void SSCSPass::cleanTarget(Target& t) {
    auto dev = m_ctx->device().logical();
    if (t.view)   { vkDestroyImageView(dev, t.view, nullptr);  t.view   = VK_NULL_HANDLE; }
    if (t.image)  { vkDestroyImage(dev, t.image, nullptr);     t.image  = VK_NULL_HANDLE; }
    if (t.memory) { m_ctx->freeMemory(t.memory);      t.memory = VK_NULL_HANDLE; }
}

void SSCSPass::initialize(VkExtent2D extent,
                          VkDescriptorSetLayout viewLayout,
                          std::uint32_t framesInFlight,
                          std::uint32_t resolutionDivisor) {
    if (m_initializationAttempted) {
        throw std::logic_error("SSCSPass generation initialization is one-shot");
    }
    m_initializationAttempted = true;
    auto dev = m_ctx->device().logical();
    m_sceneExtent = extent;
    m_resolutionDivisor = pbr::sanitizeRaymarchResolutionDivisor(resolutionDivisor);
    m_maskExtent = computeMaskExtent(extent, m_resolutionDivisor);
    m_framesInFlight = framesInFlight;
    const std::uint32_t count = framesInFlight * PresentationResourceKey::kMaxViews;
    m_targets.resize(count);
    m_descriptorSets.assign(count, VK_NULL_HANDLE);
    m_depthBindings.assign(count, DepthBinding{});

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

    for (std::uint32_t i = 0; i < count; ++i) {
        allocImage(m_targets[i], VK_FORMAT_R8_UNORM,
                   VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                       VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                   m_maskExtent);
    }

    // Prime all contact-shadow mask images to VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
    // cleared to 1.0 (unoccluded). EarlyOpaqueScene binds Set 0 binding 9 (`sscsMap`)
    // BEFORE `nameSSCS` runs, and LateOpaqueScene samples `sscsMap`; without this
    // one-shot prime, Frame 0..F-1 would bind an image in VK_IMAGE_LAYOUT_UNDEFINED
    // (VUID-09600) during EarlyOpaqueScene.
    if (count > 0u) {
        vk::ColdGraphicsCommands commands(m_ctx->device());
        const VkCommandBuffer cmd = commands.commandBuffer();

        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        const VkClearColorValue clearWhite{{1.0f, 1.0f, 1.0f, 1.0f}};
        for (std::uint32_t i = 0; i < count; ++i) {
            VkImageMemoryBarrier2 toClear{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
            toClear.srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
            toClear.srcAccessMask = VK_ACCESS_2_NONE;
            toClear.dstStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT;
            toClear.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            toClear.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            toClear.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            toClear.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toClear.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toClear.image = m_targets[i].image;
            toClear.subresourceRange = range;
            VkDependencyInfo depClear{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            depClear.imageMemoryBarrierCount = 1;
            depClear.pImageMemoryBarriers = &toClear;
            vkCmdPipelineBarrier2(cmd, &depClear);

            vkCmdClearColorImage(cmd, m_targets[i].image,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 &clearWhite, 1, &range);

            VkImageMemoryBarrier2 toRead{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
            toRead.srcStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT;
            toRead.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            toRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            toRead.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
            toRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            toRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            toRead.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toRead.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toRead.image = m_targets[i].image;
            toRead.subresourceRange = range;
            VkDependencyInfo depRead{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            depRead.imageMemoryBarrierCount = 1;
            depRead.pImageMemoryBarriers = &toRead;
            vkCmdPipelineBarrier2(cmd, &depRead);
        }

        commands.submitAndWait();
    }

    {
        std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
        // Input Depth
        bindings[0].binding = 0;
        bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[0].descriptorCount = 1;
        bindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        // Output Mask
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
            { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count },
            { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, count }
        };
        VkDescriptorPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        poolInfo.poolSizeCount = 2;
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

    CommittedShaderArtifacts artifacts;
    {
        vk::Pipeline::ComputeCreateInfo cpci{};
        cpci.computeShaderPath = "shaders/sscs.comp.spv";
        cpci.setLayouts = { viewLayout, m_setLayout };
        m_pipeline = std::make_unique<vk::Pipeline>(*m_ctx, cpci);
        artifacts.paths.push_back(cpci.computeShaderPath);
    }
    artifacts.pipelineCount = 1;
    static_assert(std::is_nothrow_move_assignable_v<CommittedShaderArtifacts>);
    m_shaderArtifacts = std::move(artifacts);
}

CommittedShaderArtifacts SSCSPass::shaderArtifacts() const {
    return m_shaderArtifacts;
}

void SSCSPass::beginFrame(std::uint32_t frameSlot) {
    if (m_framesInFlight == 0) return;
    const auto first = PresentationResourceKey{frameSlot, 0}.index(m_framesInFlight);
    for (std::uint32_t view = 0; view < PresentationResourceKey::kMaxViews; ++view) {
        m_depthBindings.at(first + view).prepared = false;
    }
}

void SSCSPass::invalidateBindings() noexcept {
    for (auto& binding : m_depthBindings) {
        binding = DepthBinding{};
    }
}

void SSCSPass::prepareDispatch(PresentationResourceKey key, VkImageView depthImageView) {
    const std::size_t currentIdx = key.index(m_framesInFlight);
    auto& binding = m_depthBindings.at(currentIdx);
    if (binding.prepared && binding.depthView != depthImageView) {
        throw std::logic_error("SSCSPass: cannot change sealed frame/view depth binding");
    }
    if (depthImageView == VK_NULL_HANDLE) {
        throw std::invalid_argument("SSCSPass: admitted dispatch requires scene depth");
    }
    if (binding.depthView != depthImageView) {
        auto dev = m_ctx->device().logical();
        VkDescriptorImageInfo depthInfo{ m_sampler, depthImageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo outInfo{ VK_NULL_HANDLE, m_targets[currentIdx].view, VK_IMAGE_LAYOUT_GENERAL };

        std::array<VkWriteDescriptorSet, 2> writes{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = m_descriptorSets[currentIdx];
        writes[0].dstBinding = 0;
        writes[0].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[0].pImageInfo = &depthInfo;

        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = m_descriptorSets[currentIdx];
        writes[1].dstBinding = 1;
        writes[1].descriptorCount = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        writes[1].pImageInfo = &outInfo;
        vkUpdateDescriptorSets(dev, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
        binding.depthView = depthImageView;
    }
    binding.prepared = true;
}

void SSCSPass::execute(VkCommandBuffer cmd, PresentationResourceKey key, VkDescriptorSet viewSet) const {
    const std::size_t currentIdx = key.index(m_framesInFlight);
    if (!m_depthBindings.at(currentIdx).prepared) {
        throw std::logic_error("SSCSPass: view dispatch was not prepared");
    }
    if (viewSet == VK_NULL_HANDLE) {
        throw std::invalid_argument("SSCSPass: requires the current view descriptor set");
    }

    VkImageMemoryBarrier2 barrierGen{};
    barrierGen.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrierGen.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    barrierGen.srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
    barrierGen.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrierGen.dstAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
    barrierGen.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrierGen.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrierGen.image = m_targets[currentIdx].image;
    barrierGen.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    VkDependencyInfo depGen{};
    depGen.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    depGen.imageMemoryBarrierCount = 1;
    depGen.pImageMemoryBarriers = &barrierGen;
    vkCmdPipelineBarrier2(cmd, &depGen);

    const auto groups = pbr::computeRaymarchDispatchGroups(
        m_maskExtent.width, m_maskExtent.height);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline->handle());
    VkDescriptorSet sets[2] = { viewSet, m_descriptorSets[currentIdx] };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline->layout(), 0, 2, sets, 0, nullptr);
    vkCmdDispatch(cmd, groups.groupsX, groups.groupsY, 1);

    VkImageMemoryBarrier2 barrierRead{};
    barrierRead.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrierRead.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrierRead.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
    barrierRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    barrierRead.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
    barrierRead.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrierRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrierRead.image = m_targets[currentIdx].image;
    barrierRead.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    
    VkDependencyInfo depRead{};
    depRead.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    depRead.imageMemoryBarrierCount = 1;
    depRead.pImageMemoryBarriers = &barrierRead;
    vkCmdPipelineBarrier2(cmd, &depRead);
}

} // namespace mgfx
