#include "HZBPass.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Context.h"
#include <bit>
#include <limits>
#include <stdexcept>
#include <utility>
#include <algorithm>
#include <cstdio>

namespace mgfx {

HZBPass::HZBPass(vk::Context* ctx) : m_ctx(ctx) {}

HZBPass::~HZBPass() {
    cleanup();
}

void HZBPass::prepare(std::uint32_t width, std::uint32_t height, std::uint32_t framesInFlight,
                      std::uint32_t viewCapacity) {
    if (!m_ctx || width == 0 || height == 0 || framesInFlight == 0 ||
        viewCapacity == 0 || viewCapacity > PresentationResourceKey::kMaxViews) {
        throw std::invalid_argument("HZBPass: invalid extent, frame slots or view capacity");
    }
    if (m_framesInFlight != 0) {
        throw std::logic_error("HZBPass: extent generation is already prepared");
    }
    // floor(log2(max dimension)) + 1, expressed without floating rounding.
    const std::uint32_t mipCount = pbr::computeHZBMipCount(width, height);
    const std::uint64_t resourceCount =
        std::uint64_t{framesInFlight} * PresentationResourceKey::kMaxViews;
    const std::uint64_t setCount = resourceCount * mipCount;
    const auto& limits = m_ctx->device().properties().limits;
    if (setCount > std::numeric_limits<std::uint32_t>::max() ||
        width > limits.maxImageDimension2D || height > limits.maxImageDimension2D ||
        limits.maxComputeWorkGroupSize[0] < pbr::kHZBWorkgroupSize ||
        limits.maxComputeWorkGroupSize[1] < pbr::kHZBWorkgroupSize ||
        limits.maxComputeWorkGroupInvocations < pbr::kHZBWorkgroupSize * pbr::kHZBWorkgroupSize) {
        throw std::invalid_argument("HZBPass: extent, descriptor or workgroup demand exceeds limits");
    }
    std::vector<MipDispatch> dispatches(mipCount);
    for (std::uint32_t mip = 0; mip < mipCount; ++mip) {
        const auto dispatch = pbr::computeHZBMipDispatch(width, height, mip);
        if (dispatch.groupsX > limits.maxComputeWorkGroupCount[0] ||
            dispatch.groupsY > limits.maxComputeWorkGroupCount[1]) {
            throw std::invalid_argument("HZBPass: mip dispatch exceeds device limits");
        }
        dispatches[mip] = dispatch;
    }

    try {
        auto dev = m_ctx->device().logical();
        m_width = width;
        m_height = height;
        m_framesInFlight = framesInFlight;
        m_viewCapacity = viewCapacity;
        m_mips = mipCount;
        m_mipDispatches = std::move(dispatches);
        m_hzbImages.resize(resourceCount);
        m_mipViews.resize(resourceCount);
        m_descriptorSets.resize(resourceCount);
        m_depthBindings.assign(resourceCount, DepthBinding{});

        for (std::size_t f = 0; f < resourceCount; ++f) {
            const bool active = f % PresentationResourceKey::kMaxViews < m_viewCapacity;
            const std::uint32_t laneMips = active ? m_mips : 1u;
            vk::Image::CreateInfo ici{};
            ici.width = active ? width : 1u;
            ici.height = active ? height : 1u;
            ici.format = VK_FORMAT_R32_SFLOAT;
            ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            ici.explicitMipLevels = laneMips;
            m_hzbImages[f] = std::make_unique<vk::Image>(*m_ctx, ici);
            // Each slot/view owns a pyramid and visibility history. Early cull
            // uses history bits without reading this pyramid; LateCull samples
            // this slot/view's current build. This is not a frame N-1 pyramid.
            // Prime a legal sampled layout before descriptor use, including
            // first use and dormant lanes, without claiming initialized depth
            // values or visibility. Active mips are fully rebuilt before late
            // occlusion. execute()'s UNDEFINED→GENERAL discard transition is
            // unchanged; priming does not authorize reading unwritten contents.
            m_hzbImages[f]->primeLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

            m_mipViews[f].resize(laneMips);
            for (std::uint32_t m = 0; m < laneMips; ++m) {
                VkImageViewCreateInfo vci{};
                vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                vci.image = m_hzbImages[f]->handle();
                vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
                vci.format = VK_FORMAT_R32_SFLOAT;
                vci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, m, 1, 0, 1 };
                VkImageView view = VK_NULL_HANDLE;
                VK_CHECK(vkCreateImageView(dev, &vci, nullptr, &view));
                m_mipViews[f][m] = view;
            }
        }

        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = VK_FILTER_NEAREST;
        sci.minFilter = VK_FILTER_NEAREST;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.maxLod = static_cast<float>(m_mips);
        VkSampler sampler = VK_NULL_HANDLE;
        VK_CHECK(vkCreateSampler(dev, &sci, nullptr, &sampler));
        m_sampler = sampler;

        m_setLayout = vk::DescriptorSetLayoutBuilder()
            .addBinding(0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_COMPUTE_BIT)
            .addBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT)
            .build(dev);

        // Hi-Z resources are recreated as one pass-owned bundle on a presentation
        // resize. Keeping their descriptor pool local makes the old descriptors
        // reclaimable with the old images and views; allocating them from the
        // engine-wide pool would retain every obsolete resize generation.
        const std::uint32_t descriptorSetCount =
            static_cast<std::uint32_t>(setCount);
        const std::array<VkDescriptorPoolSize, 2> poolSizes{{
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, descriptorSetCount},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, descriptorSetCount},
        }};
        VkDescriptorPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        poolInfo.maxSets = descriptorSetCount;
        poolInfo.poolSizeCount = static_cast<std::uint32_t>(poolSizes.size());
        poolInfo.pPoolSizes = poolSizes.data();
        VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
        VK_CHECK(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &descriptorPool));
        m_descriptorPool = descriptorPool;

        vk::Pipeline::ComputeCreateInfo cci{};
        cci.computeShaderPath = "shaders/hzb_reduce.comp.spv";
        CommittedShaderArtifacts artifacts{};
        artifacts.paths.push_back(cci.computeShaderPath);
        cci.pushConstantSize = sizeof(ReduceConstants);
        cci.pushConstantStages = VK_SHADER_STAGE_COMPUTE_BIT;
        cci.setLayouts = { m_setLayout };
#if defined(MGFX_ENABLE_HZB_GATHER) && MGFX_ENABLE_HZB_GATHER
        const VkBool32 gatherReduction = VK_TRUE;
#else
        const VkBool32 gatherReduction = VK_FALSE;
#endif
        const VkSpecializationMapEntry gatherEntry{0, 0, sizeof(gatherReduction)};
        const VkSpecializationInfo specialization{1, &gatherEntry,
                                                   sizeof(gatherReduction), &gatherReduction};
        cci.computeSpecializationInfo = &specialization;
        m_pipeline = std::make_unique<vk::Pipeline>(*m_ctx, cci);
        std::fprintf(stderr, "[mgfx] HZB reduction: %s (scalar odd-footprint fallback)\n",
                     gatherReduction ? "texture gather" : "scalar");

        // Active lanes bind the scene depth later for mip 0; dormant lanes bind
        // their sole mip view to every retained descriptor slot and never dispatch.
        std::vector<VkDescriptorSetLayout> setLayouts(m_mips, m_setLayout);
        std::vector<VkDescriptorImageInfo> imageInfos;
        std::vector<VkWriteDescriptorSet> writes;
        imageInfos.resize(static_cast<std::size_t>(m_mips) * 2u);
        writes.resize(static_cast<std::size_t>(m_mips) * 2u);
        for (std::size_t f = 0; f < resourceCount; ++f) {
            const bool active = f % PresentationResourceKey::kMaxViews < m_viewCapacity;
            m_descriptorSets[f].resize(m_mips);
            if (m_mips > 0) {
                VkDescriptorSetAllocateInfo allocInfo{};
                allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
                allocInfo.descriptorPool = m_descriptorPool;
                allocInfo.descriptorSetCount = m_mips;
                allocInfo.pSetLayouts = setLayouts.data();
                VK_CHECK(vkAllocateDescriptorSets(dev, &allocInfo, m_descriptorSets[f].data()));
            }
            const std::uint32_t firstMip = active ? 1u : 0u;
            if (firstMip < m_mips) {
                for (std::uint32_t m = firstMip; m < m_mips; ++m) {
                    const std::size_t baseIdx = static_cast<std::size_t>(m - firstMip) * 2u;

                    VkDescriptorImageInfo& in = imageInfos[baseIdx];
                    in = {};
                    in.sampler = m_sampler;
                    in.imageView = m_mipViews[f][active ? m - 1 : 0u];
                    in.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

                    VkDescriptorImageInfo& out = imageInfos[baseIdx + 1u];
                    out = {};
                    out.imageView = m_mipViews[f][active ? m : 0u];
                    out.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

                    VkWriteDescriptorSet& w0 = writes[baseIdx];
                    w0 = {};
                    w0.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    w0.dstSet = m_descriptorSets[f][m];
                    w0.dstBinding = 0;
                    w0.descriptorCount = 1;
                    w0.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                    w0.pImageInfo = &in;

                    VkWriteDescriptorSet& w1 = writes[baseIdx + 1u];
                    w1 = {};
                    w1.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    w1.dstSet = m_descriptorSets[f][m];
                    w1.dstBinding = 1;
                    w1.descriptorCount = 1;
                    w1.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                    w1.pImageInfo = &out;
                }
                vkUpdateDescriptorSets(
                    dev,
                    (m_mips - firstMip) * 2u,
                    writes.data(),
                    0,
                    nullptr);
            }
        }
        artifacts.pipelineCount = 1;
        m_shaderArtifacts = std::move(artifacts);
    } catch (...) {
        cleanup();
        throw;
    }
}

void HZBPass::cleanup() {
    m_shaderArtifacts = {};
    m_pipeline.reset();
    if (!m_ctx) return;
    auto dev = m_ctx->device().logical();
    if (m_sampler) {
        vkDestroySampler(dev, m_sampler, nullptr);
        m_sampler = VK_NULL_HANDLE;
    }
    for (auto& frameViews : m_mipViews) {
        for (auto v : frameViews) {
            if (v) vkDestroyImageView(dev, v, nullptr);
        }
    }
    m_mipViews.clear();
    m_descriptorSets.clear();
    m_depthBindings.clear();
    m_mipDispatches.clear();
    if (m_descriptorPool) {
        vkDestroyDescriptorPool(dev, m_descriptorPool, nullptr);
        m_descriptorPool = VK_NULL_HANDLE;
    }
    if (m_setLayout) {
        vkDestroyDescriptorSetLayout(dev, m_setLayout, nullptr);
        m_setLayout = VK_NULL_HANDLE;
    }
    m_hzbImages.clear();
    m_width = 0;
    m_height = 0;
    m_mips = 0;
    m_framesInFlight = 0;
    m_viewCapacity = 0;
}

CommittedShaderArtifacts HZBPass::shaderArtifacts() const {
    return m_shaderArtifacts;
}

void HZBPass::beginFrame(std::uint32_t frameSlot) {
    const auto first = PresentationResourceKey{frameSlot, 0}.index(m_framesInFlight);
    for (std::uint32_t view = 0; view < PresentationResourceKey::kMaxViews; ++view) {
        m_depthBindings.at(first + view).prepared = false;
    }
}

void HZBPass::validateDispatch(PresentationResourceKey key, VkImageView inputDepth) const {
    const auto resourceIndex = key.index(m_framesInFlight);
    if (key.viewSlot >= m_viewCapacity) {
        throw std::out_of_range("HZBPass: view is outside the generation capacity");
    }
    if (m_depthBindings.at(resourceIndex).prepared) {
        throw std::logic_error("HZBPass: view dispatch is already prepared");
    }
    if (inputDepth == VK_NULL_HANDLE) {
        throw std::invalid_argument("HZBPass: admitted dispatch requires scene depth");
    }
}

void HZBPass::prepareDispatch(PresentationResourceKey key, VkImageView inputDepth) {
    validateDispatch(key, inputDepth);
    const auto resourceIndex = key.index(m_framesInFlight);
    auto& binding = m_depthBindings.at(resourceIndex);
    auto dev = m_ctx->device().logical();

    // Mip 0 reads the per-frame scene depth; rewrite its set only when the
    // view changes (a redundant update would invalidate pending CBs that
    // still reference the set).
    if (binding.input != inputDepth) {
        VkDescriptorImageInfo in{};
        in.sampler = m_sampler;
        in.imageView = inputDepth;
        in.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkDescriptorImageInfo out{};
        out.imageView = m_mipViews[resourceIndex][0];
        out.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

        VkWriteDescriptorSet w[2]{};
        w[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[0].dstSet = m_descriptorSets[resourceIndex][0];
        w[0].dstBinding = 0;
        w[0].descriptorCount = 1;
        w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[0].pImageInfo = &in;
        w[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[1].dstSet = m_descriptorSets[resourceIndex][0];
        w[1].dstBinding = 1;
        w[1].descriptorCount = 1;
        w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        w[1].pImageInfo = &out;
        vkUpdateDescriptorSets(dev, 2, w, 0, nullptr);
        binding.input = inputDepth;
    }

    binding.prepared = true;
}

void HZBPass::execute(VkCommandBuffer cmd, PresentationResourceKey key) const {
    const auto resourceIndex = key.index(m_framesInFlight);
    if (key.viewSlot >= m_viewCapacity) {
        throw std::out_of_range("HZBPass: view is outside the generation capacity");
    }
    if (!m_depthBindings.at(resourceIndex).prepared) {
        throw std::logic_error("HZBPass: view dispatch was not prepared");
    }

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline->handle());

    VkImageMemoryBarrier2 mipBarrier{};
    mipBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    mipBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    mipBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    mipBarrier.image = m_hzbImages[resourceIndex]->handle();

    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &mipBarrier;

    // Every mip level of the Hi-Z pyramid is rebuilt from scratch each frame.
    // Transition the entire mip chain (0 .. m_mips - 1) from UNDEFINED to
    // GENERAL in a single barrier before dispatching mip 0, cutting per-eye
    // HZB barrier submissions from 2 * m_mips down to 1 + m_mips.
    if (m_mips > 0u) {
        mipBarrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        mipBarrier.srcAccessMask = VK_ACCESS_2_NONE;
        mipBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mipBarrier.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        mipBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        mipBarrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        mipBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, m_mips, 0, 1 };
        vkCmdPipelineBarrier2(cmd, &dependency);
    }

    for (std::uint32_t m = 0; m < m_mips; ++m) {
        const auto& dispatch = m_mipDispatches[m];
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline->layout(), 0, 1,
                                &m_descriptorSets[resourceIndex][m], 0, nullptr);
        vkCmdPushConstants(cmd, m_pipeline->layout(), VK_SHADER_STAGE_COMPUTE_BIT, 0,
                           sizeof(ReduceConstants), &dispatch.constants);
        vkCmdDispatch(cmd, dispatch.groupsX, dispatch.groupsY, 1);

        // Publish the freshly written level for sampling by the next reduce
        // dispatch and by the later occlusion-culling pass. Keeping the exact
        // compute read/write scopes makes the dependency visible and avoids a
        // renderer-wide catch-all barrier.
        mipBarrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mipBarrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        mipBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mipBarrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        mipBarrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        mipBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        mipBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, m, 1, 0, 1 };
        vkCmdPipelineBarrier2(cmd, &dependency);
    }
}

void HZBPass::prepare() {
    if (m_width > 0 && m_height > 0 && m_framesInFlight > 0) {
        prepare(m_width, m_height, m_framesInFlight);
    }
}

void HZBPass::execute(const vk::FrameContext& /*fc*/) {
}

void HZBPass::validate(std::vector<std::string>& failures) const {
    if (m_setLayout == VK_NULL_HANDLE) {
        failures.push_back("HZBPass: descriptor set layout is null");
    }
    if (!m_pipeline) {
        failures.push_back("HZBPass: pipeline is null");
    }
}

void HZBPass::initialize(std::uint32_t width, std::uint32_t height, std::uint32_t framesInFlight) {
    prepare(width, height, framesInFlight);
}

void HZBPass::resize(std::uint32_t width, std::uint32_t height) {
    std::uint32_t fif = m_framesInFlight ? m_framesInFlight : 2;
    const std::uint32_t viewCapacity = m_viewCapacity ? m_viewCapacity : PresentationResourceKey::kMaxViews;
    cleanup();
    prepare(width, height, fif, viewCapacity);
}

void HZBPass::execute(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView inputDepth) {
    PresentationResourceKey key{frameIndex, viewSlot};
    prepareDispatch(key, inputDepth);
    execute(cmd, key);
}

void HZBPass::record(VkCommandBuffer cmd, PresentationResourceKey key, VkImageView inputDepth) {
    prepareDispatch(key, inputDepth);
    execute(cmd, key);
}

void HZBPass::record(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView inputDepth) {
    execute(cmd, frameIndex, viewSlot, inputDepth);
}

void HZBPass::buildFromDepth(VkCommandBuffer cmd, PresentationResourceKey key, VkImageView inputDepth) {
    record(cmd, key, inputDepth);
}

void HZBPass::buildFromDepth(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView inputDepth) {
    record(cmd, frameIndex, viewSlot, inputDepth);
}

void HZBPass::buildPhase1(VkCommandBuffer cmd, PresentationResourceKey key, VkImageView inputDepth) {
    record(cmd, key, inputDepth);
}

void HZBPass::buildPhase1(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView inputDepth) {
    record(cmd, frameIndex, viewSlot, inputDepth);
}

void HZBPass::buildPhase2(VkCommandBuffer cmd, PresentationResourceKey key, VkImageView inputDepth) {
    record(cmd, key, inputDepth);
}

void HZBPass::buildPhase2(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot, VkImageView inputDepth) {
    record(cmd, frameIndex, viewSlot, inputDepth);
}

} // namespace mgfx
