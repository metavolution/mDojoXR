#include "mgfx/ProceduralWorldPass.h"
#include "mgfx/ProceduralDescriptorLayout.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/ShaderVariant.h"
#include "mgfx/vk/Swapchain.h"
#include "HDRPass.h"
#include "PostProcessPipeline.h"
#include "mgfx/pbr/RenderSchema.h"
#include <array>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace mgfx {

ProceduralWorldPass::ProceduralWorldPass(vk::Context* ctx, Config config)
    : m_ctx(ctx), m_config(config) {
    if (!m_ctx || m_config.framesInFlight == 0 ||
        m_config.viewSetLayout == VK_NULL_HANDLE ||
        m_config.hdrFormat == VK_FORMAT_UNDEFINED ||
        m_config.depthFormat == VK_FORMAT_UNDEFINED) {
        throw std::invalid_argument(
            "ProceduralWorldPass requires a complete construction contract");
    }
    auto dev = m_ctx->device().logical();
    
    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = static_cast<std::uint32_t>(kProceduralDescriptorBindings.size());
    layoutInfo.pBindings = kProceduralDescriptorBindings.data();
    
    VK_CHECK(vkCreateDescriptorSetLayout(dev, &layoutInfo, nullptr, &m_proceduralSetLayout));
    m_depthFormat = m_config.depthFormat;
}

void ProceduralWorldPass::prepareGeometry() {
    if (m_pendingDepthFormat) {
        throw std::logic_error("procedural geometry requires the depth format transaction to settle");
    }
    if (m_geometryReady) return;
    if (m_config.framesInFlight > std::numeric_limits<std::uint32_t>::max() /
                                      PresentationResourceKey::kMaxViews) {
        throw std::length_error("procedural geometry descriptor capacity overflow");
    }
    const std::uint32_t count = m_config.framesInFlight * PresentationResourceKey::kMaxViews;
    std::vector<VkDescriptorSet> sets(count, VK_NULL_HANDLE);
    std::vector<VkImageView> boundViews(count, VK_NULL_HANDLE);
    std::vector<VkImageMemoryBarrier2> primeBarriers(count);
    std::vector<PreparedGeometryDraw> geometryDraws(count);
    std::vector<bool> geometryDrawSealed(count, false);
    std::vector<VkDescriptorSetLayout> layouts(count);
    VkDescriptorSetLayout temporalLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    PipelineGeneration generation{};
    const auto device = m_ctx->device().logical();
    try {
        VkDescriptorSetLayoutBinding binding{};
        binding.binding = 0;
        binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount = 1;
        binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo layoutInfo{};
        layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        layoutInfo.bindingCount = 1;
        layoutInfo.pBindings = &binding;
        VK_CHECK(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &temporalLayout));

        VkSamplerCreateInfo samplerInfo{};
        samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        samplerInfo.magFilter = VK_FILTER_LINEAR;
        samplerInfo.minFilter = VK_FILTER_LINEAR;
        samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        VK_CHECK(vkCreateSampler(device, &samplerInfo, nullptr, &sampler));

        const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count};
        VkDescriptorPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = &poolSize;
        poolInfo.maxSets = count;
        VK_CHECK(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool));
        std::fill(layouts.begin(), layouts.end(), temporalLayout);
        VkDescriptorSetAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocInfo.descriptorPool = pool;
        allocInfo.descriptorSetCount = count;
        allocInfo.pSetLayouts = layouts.data();
        VK_CHECK(vkAllocateDescriptorSets(device, &allocInfo, sets.data()));
        generation = buildPipelineGeneration(m_depthFormat, temporalLayout);
    } catch (...) {
        // The pipeline layout borrows temporalLayout; destroy pipelines first.
        generation = {};
        if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
        if (sampler) vkDestroySampler(device, sampler, nullptr);
        if (temporalLayout) vkDestroyDescriptorSetLayout(device, temporalLayout, nullptr);
        throw;
    }
    m_temporalSetLayout = temporalLayout;
    m_temporalDescriptorPool = pool;
    m_temporalSampler = sampler;
    m_temporalDescriptorSets = std::move(sets);
    m_boundTemporalViews = std::move(boundViews);
    m_temporalPrimeBarriers = std::move(primeBarriers);
    m_geometryDraws = std::move(geometryDraws);
    m_geometryDrawSealed = std::move(geometryDrawSealed);
    m_temporalPrimed = false;
    publishPipelineGeneration(std::move(generation));
    m_geometryReady = true;
}

ProceduralWorldPass::PipelineGeneration
ProceduralWorldPass::buildPipelineGeneration(
        VkFormat depthFormat, VkDescriptorSetLayout temporalSetLayout) const {
    if (depthFormat == VK_FORMAT_UNDEFINED) {
        throw std::invalid_argument("ProceduralWorldPass requires a concrete depth format");
    }

    PipelineGeneration generation{};
    generation.depthFormat = depthFormat;

    vk::Pipeline::CreateInfo pci{};
    pci.vertexShaderPath = "shaders/post.vert.spv";
    const auto hdrOnlyShader = vk::shaderVariantPath(
        "shaders/procedural_world.frag", {{"MGFX_PROCEDURAL_WRITE_NORMAL_GBUFFER", "0"}});
    const auto gbufferShader = m_config.velocityBufferRequired
        ? std::string{"shaders/procedural_world.frag.spv"}
        : vk::shaderVariantPath(
            "shaders/procedural_world.frag", {{"MGFX_PROCEDURAL_WRITE_VELOCITY", "0"}});
    pci.fragmentShaderPath = hdrOnlyShader;
    pci.setLayouts = {
        m_config.viewSetLayout,
        m_proceduralSetLayout,
        temporalSetLayout,
    };
    pci.pushConstantSize = 128;
    pci.pushConstantStages = VK_SHADER_STAGE_FRAGMENT_BIT;

    // Procedural worlds render into the same canonical HDR attachment as mesh
    // content. Consume the resolved Engine configuration rather than relying
    // on a coincidentally matching hard-coded format.
    pci.colorFormat = m_config.hdrFormat;
    pci.depthFormat = depthFormat;
    pci.rasterizationSamples = m_config.sampleCount;
    pci.depthTest = true;
    pci.depthWrite = true;
    pci.alphaBlend = false;
    pci.additiveBlend = false;
    pci.vertexInput = vk::noVertexInput();
    pci.cullMode = VK_CULL_MODE_NONE;

    VkSpecializationMapEntry specEntry{};
    specEntry.constantID = 0;
    specEntry.offset = 0;
    specEntry.size = sizeof(std::uint32_t);

    std::uint32_t fractalType = 0;
    VkSpecializationInfo specInfo{};
    specInfo.mapEntryCount = 1;
    specInfo.pMapEntries = &specEntry;
    specInfo.dataSize = sizeof(std::uint32_t);
    specInfo.pData = &fractalType;
    pci.fragmentSpecializationInfo = &specInfo;

    generation.pipelines.reserve(FRACTAL_VARIANT_COUNT);
    for (std::uint32_t i = 0; i < FRACTAL_VARIANT_COUNT; ++i) {
        fractalType = i;
        generation.pipelines.push_back(std::make_unique<vk::Pipeline>(*m_ctx, pci));
    }

    pci.fragmentShaderPath = gbufferShader;
    pci.additionalColorFormats = {m_config.hdrFormat};
    if (m_config.velocityBufferRequired)
        pci.additionalColorFormats.push_back(VK_FORMAT_R16G16_SFLOAT);
    generation.pipelinesGBuffer.reserve(FRACTAL_VARIANT_COUNT);
    for (std::uint32_t i = 0; i < FRACTAL_VARIANT_COUNT; ++i) {
        fractalType = i;
        generation.pipelinesGBuffer.push_back(std::make_unique<vk::Pipeline>(*m_ctx, pci));
    }

    // The mist variants share the same rendering compatibility key even when
    // depth testing is disabled, so rebuild them with the depth generation.
    pci.additiveBlend = true;
    pci.depthWrite = false;
    pci.depthTest = false;
    pci.maskAdditionalAttachmentsForBlend = true;
    fractalType = 0;
    generation.mistPipelineGBuffer = std::make_unique<vk::Pipeline>(*m_ctx, pci);
    pci.additionalColorFormats.clear();
    pci.fragmentShaderPath = hdrOnlyShader;
    generation.mistPipeline = std::make_unique<vk::Pipeline>(*m_ctx, pci);

    return generation;
}

void ProceduralWorldPass::publishPipelineGeneration(PipelineGeneration&& generation) noexcept {
    m_depthFormat = generation.depthFormat;
    m_pipelines = std::move(generation.pipelines);
    m_pipelinesGBuffer = std::move(generation.pipelinesGBuffer);
    m_mistPipeline = std::move(generation.mistPipeline);
    m_mistPipelineGBuffer = std::move(generation.mistPipelineGBuffer);
}

bool ProceduralWorldPass::prepareDepthFormat(VkFormat depthFormat) {
    discardPreparedDepthFormat();
    if (depthFormat == VK_FORMAT_UNDEFINED) {
        throw std::invalid_argument("ProceduralWorldPass requires a concrete depth format");
    }
    if (depthFormat == m_depthFormat) return false;
    if (m_geometryReady) {
        m_preparedDepthGeneration = std::make_unique<PipelineGeneration>(
            buildPipelineGeneration(depthFormat, m_temporalSetLayout));
    }
    m_pendingDepthFormat = depthFormat;
    return true;
}

void ProceduralWorldPass::commitPreparedDepthFormat() noexcept {
    if (!m_pendingDepthFormat) return;

    m_depthFormat = *m_pendingDepthFormat;
    if (m_preparedDepthGeneration) {
        auto& pending = *m_preparedDepthGeneration;
        m_pipelines.swap(pending.pipelines);
        m_pipelinesGBuffer.swap(pending.pipelinesGBuffer);
        m_mistPipeline.swap(pending.mistPipeline);
        m_mistPipelineGBuffer.swap(pending.mistPipelineGBuffer);
    }
    m_preparedDepthGeneration.reset();
    m_pendingDepthFormat.reset();
}

void ProceduralWorldPass::discardPreparedDepthFormat() noexcept {
    m_preparedDepthGeneration.reset();
    m_pendingDepthFormat.reset();
}

ProceduralWorldPass::~ProceduralWorldPass() {
    discardPreparedDepthFormat();
    m_pipelines.clear();
    m_pipelinesGBuffer.clear();
    m_mistPipeline.reset();
    m_mistPipelineGBuffer.reset();
    m_mediaMistPipeline.reset();
    m_mediaEnvironmentPipeline.reset();
    m_mediaDepthBindings.clear();
    m_mediaDepthArena.reset();
    if (m_mediaDepthLayout) {
        vkDestroyDescriptorSetLayout(m_ctx->device().logical(), m_mediaDepthLayout, nullptr);
    }
    if (m_environmentSetLayout) {
        vkDestroyDescriptorSetLayout(m_ctx->device().logical(), m_environmentSetLayout, nullptr);
    }
    if (m_proceduralSetLayout) {
        vkDestroyDescriptorSetLayout(m_ctx->device().logical(), m_proceduralSetLayout, nullptr);
    }
    if (m_temporalSetLayout) {
        vkDestroyDescriptorSetLayout(m_ctx->device().logical(), m_temporalSetLayout, nullptr);
    }
    if (m_temporalDescriptorPool) {
        vkDestroyDescriptorPool(m_ctx->device().logical(), m_temporalDescriptorPool, nullptr);
    }
    if (m_temporalSampler) {
        vkDestroySampler(m_ctx->device().logical(), m_temporalSampler, nullptr);
    }
}

void ProceduralWorldPass::ensureMediaResources() {
    if (m_mediaDepthLayout != VK_NULL_HANDLE) return;
    if (m_config.sampleCount != VK_SAMPLE_COUNT_1_BIT) {
        throw std::invalid_argument("media requires single-sample opaque depth and HDR");
    }
    if (m_proceduralSetLayout == VK_NULL_HANDLE ||
        m_config.framesInFlight > std::numeric_limits<std::uint32_t>::max() /
                                      PresentationResourceKey::kMaxViews) {
        throw std::logic_error("media descriptor capacity or producer layout is invalid");
    }
    const auto count = m_config.framesInFlight * PresentationResourceKey::kMaxViews;
    std::vector<PreparedMediaDepth> bindings(count);
    VkDescriptorSetLayout depthLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout environmentLayout = VK_NULL_HANDLE;
    std::unique_ptr<vk::DescriptorAllocator> arena;
    std::unique_ptr<vk::Pipeline> mist;
    std::unique_ptr<vk::Pipeline> environment;
    const auto device = m_ctx->device().logical();
    try {
        depthLayout = vk::DescriptorSetLayoutBuilder()
            .addBinding(0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                        VK_SHADER_STAGE_FRAGMENT_BIT)
            .build(device);
        environmentLayout = vk::DescriptorSetLayoutBuilder()
            .addBinding(0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                        VK_SHADER_STAGE_FRAGMENT_BIT)
            .addBinding(1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                        VK_SHADER_STAGE_FRAGMENT_BIT)
            .build(device);
        arena = std::make_unique<vk::DescriptorAllocator>(
            *m_ctx, count, std::vector<VkDescriptorPoolSize>{
                {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count}});

        vk::Pipeline::CreateInfo info{};
        info.vertexShaderPath = "shaders/post.vert.spv";
        info.fragmentShaderPath = "shaders/mist_volume.frag.spv";
        info.setLayouts = {m_config.viewSetLayout, m_proceduralSetLayout, depthLayout};
        info.pushConstantSize = 0;
        info.colorFormat = m_config.hdrFormat;
        info.depthFormat = VK_FORMAT_UNDEFINED;
        info.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        info.depthTest = false;
        info.depthWrite = false;
        info.blendMode = vk::Pipeline::BlendMode::AdditiveWithCoverage;
        info.vertexInput = vk::noVertexInput();
        info.cullMode = VK_CULL_MODE_NONE;
        mist = std::make_unique<vk::Pipeline>(*m_ctx, info);

        info.fragmentShaderPath = "shaders/environment_volume.frag.spv";
        info.setLayouts = {m_config.viewSetLayout, environmentLayout, depthLayout};
        info.blendMode = vk::Pipeline::BlendMode::PremultipliedAlphaOver;
        environment = std::make_unique<vk::Pipeline>(*m_ctx, info);
    } catch (...) {
        environment.reset();
        mist.reset();
        arena.reset();
        if (environmentLayout) vkDestroyDescriptorSetLayout(device, environmentLayout, nullptr);
        if (depthLayout) vkDestroyDescriptorSetLayout(device, depthLayout, nullptr);
        throw;
    }
    m_mediaDepthLayout = depthLayout;
    m_environmentSetLayout = environmentLayout;
    m_mediaDepthArena = std::move(arena);
    m_mediaDepthBindings = std::move(bindings);
    m_mediaMistPipeline = std::move(mist);
    m_mediaEnvironmentPipeline = std::move(environment);
}

ProceduralWorldPass::PreparedMediaDepth ProceduralWorldPass::prepareMediaDepth(
        std::uint32_t frameIndex, std::uint32_t viewSlot,
        std::uint64_t targetGeneration, VkImage image, VkImageView view,
        VkSampler sampler, VkExtent2D extent) {
    const auto index = PresentationResourceKey{frameIndex, viewSlot}.index(m_config.framesInFlight);
    if (targetGeneration == 0 || image == VK_NULL_HANDLE || view == VK_NULL_HANDLE ||
        sampler == VK_NULL_HANDLE || extent.width == 0 || extent.height == 0) {
        throw std::invalid_argument("media requires a qualified opaque depth target");
    }
    ensureMediaResources();
    auto& binding = m_mediaDepthBindings.at(index);
    if (binding.set == VK_NULL_HANDLE) binding.set = m_mediaDepthArena->allocate(m_mediaDepthLayout);
    if (binding.targetGeneration != targetGeneration || binding.image != image ||
        binding.view != view || binding.sampler != sampler ||
        binding.extent.width != extent.width || binding.extent.height != extent.height) {
        const VkDescriptorImageInfo info{sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = binding.set;
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &info;
        vkUpdateDescriptorSets(m_ctx->device().logical(), 1, &write, 0, nullptr);
    }
    binding = {binding.set, image, view, sampler, targetGeneration, frameIndex, viewSlot, extent};
    return binding;
}

void ProceduralWorldPass::executeMedia(VkCommandBuffer cmd, const PreparedMediaDraw& draw) {
    if (cmd == VK_NULL_HANDLE || !draw.valid()) {
        throw std::invalid_argument("media draw requires a qualified full-size target and inputs");
    }
    const auto index = PresentationResourceKey{draw.depth.frameIndex, draw.depth.viewSlot}
        .index(m_config.framesInFlight);
    if (index >= m_mediaDepthBindings.size()) throw std::logic_error("media depth was not prepared");
    const auto& current = m_mediaDepthBindings[index];
    if (current.set != draw.depth.set || current.image != draw.depth.image ||
        current.view != draw.depth.view || current.sampler != draw.depth.sampler ||
        current.targetGeneration != draw.depth.targetGeneration ||
        current.extent.width != draw.depth.extent.width ||
        current.extent.height != draw.depth.extent.height) {
        throw std::logic_error("media depth descriptor does not match the prepared target");
    }
    const auto* pipeline = draw.kind == MediaKind::Mist
        ? m_mediaMistPipeline.get() : m_mediaEnvironmentPipeline.get();
    if (!pipeline) throw std::logic_error("media pipeline was not prepared");

    VkRenderingAttachmentInfo color{};
    color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    color.imageView = draw.hdrTarget;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering.renderArea = {draw.offset, draw.extent};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    vkCmdBeginRendering(cmd, &rendering);
    pipeline->bindAndSetViewport(cmd, draw.extent, draw.offset);
    const std::array<VkDescriptorSet, 3> sets{draw.viewSet, draw.producerSet, draw.depth.set};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->layout(),
                            0, static_cast<std::uint32_t>(sets.size()), sets.data(), 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);
}

void ProceduralWorldPass::beginGeometryFrame(std::uint32_t frameIndex) {
    // Engine calls this only after the frame slot has retired.
    for (std::uint32_t slot = 0; slot < PresentationResourceKey::kMaxViews; ++slot) {
        const auto index = temporalIndex(frameIndex, slot);
        if (index < m_geometryDrawSealed.size()) m_geometryDrawSealed[index] = false;
    }
}

const ProceduralWorldPass::PreparedGeometryDraw& ProceduralWorldPass::prepareGeometryDraw(
        const vk::FrameContext& fc, const FrameViewContext& view,
        const FrameRenderPlan& plan, PostProcessPipeline& postPipeline,
        VkExtent2D extent, VkOffset2D offset) {
    const auto& payload = plan.proceduralPayload;
    if (payload.descriptorSet != VK_NULL_HANDLE && !payload.validPushConstants()) {
        throw std::invalid_argument("Procedural push constant size must be at most 128 bytes and a multiple of 4");
    }
    if (!m_geometryReady) throw std::logic_error("procedural geometry must be prepared before declaration");
    if (m_pendingDepthFormat)
        throw std::logic_error("procedural geometry requires the depth format transaction to settle");
    const PresentationResourceKey key{fc.frameIndex, view.resourceViewSlot};
    const auto index = key.index(m_config.framesInFlight);
    if (m_geometryDrawSealed.at(index))
        throw std::logic_error("procedural geometry view was already declared for this frame");
    auto* hdr = postPipeline.hdrPass();
    const auto& targets = view.sceneTargets;
    if (!hdr || payload.descriptorSet == VK_NULL_HANDLE || view.viewSet == VK_NULL_HANDLE ||
        view.targetGeneration == 0 || view.targetGeneration != postPipeline.targetGeneration() ||
        targets.key.frameSlot != key.frameSlot || targets.key.viewSlot != key.viewSlot ||
        targets.samples != VK_SAMPLE_COUNT_1_BIT || m_config.sampleCount != VK_SAMPLE_COUNT_1_BIT ||
        targets.colorFormat != m_config.hdrFormat || targets.depthFormat != m_depthFormat ||
        extent.width == 0 || extent.height == 0 || extent.width != targets.extent.width ||
        extent.height != targets.extent.height || offset.x != 0 || offset.y != 0 ||
        (plan.writeVelocityBuffer && !plan.writeNormalGBuffer) ||
        (plan.writeNormalGBuffer && plan.writeVelocityBuffer != m_config.velocityBufferRequired)) {
        throw std::invalid_argument("procedural geometry requires matching frame, generation and attachment plan");
    }
    const auto committedExtent = hdr->extent(key.viewSlot);
    const auto& committedConfig = hdr->config();
    if (extent.width != committedExtent.width || extent.height != committedExtent.height ||
        committedConfig.samples != targets.samples || committedConfig.hdrFormat != targets.colorFormat ||
        committedConfig.depthFormat != targets.depthFormat) {
        throw std::invalid_argument("procedural geometry target metadata does not match the committed HDR generation");
    }
    const auto matches = [](const FrameImageTarget& candidate, const HDRPass::Target& actual) {
        return candidate.valid() && candidate.image == actual.image && candidate.view == actual.view;
    };
    if (!matches(targets.color, hdr->hdrTarget(key.frameSlot, key.viewSlot)) ||
        !matches(targets.depth, hdr->depthTarget(key.frameSlot, key.viewSlot)) ||
        (plan.writeNormalGBuffer && !matches(targets.normal, hdr->normalTarget(key.frameSlot, key.viewSlot))) ||
        (plan.writeVelocityBuffer && !matches(targets.velocity, hdr->velocityTarget(key.frameSlot, key.viewSlot)))) {
        throw std::invalid_argument("procedural geometry attachments do not match the committed HDR targets");
    }
    const auto prevFrameIdx = (key.frameSlot + m_config.framesInFlight - 1) % m_config.framesInFlight;
    const auto& previous = hdr->hdrTarget(prevFrameIdx, key.viewSlot);
    if (previous.image == VK_NULL_HANDLE || previous.view == VK_NULL_HANDLE ||
        m_temporalDescriptorSets.at(index) == VK_NULL_HANDLE || m_temporalSampler == VK_NULL_HANDLE)
        throw std::invalid_argument("procedural geometry requires a complete temporal binding");
    if (m_temporalBarrierGeneration != 0 &&
        (m_temporalBarrierGeneration != view.targetGeneration || m_temporalBarrierOwner != hdr))
        throw std::logic_error("procedural temporal history must be invalidated before target replacement");
    if (m_temporalBarrierGeneration == 0) {
        // Validate the complete family before sealing its immutable prime inputs.
        for (std::uint32_t frameSlot = 0; frameSlot < m_config.framesInFlight; ++frameSlot) {
            for (std::uint32_t historyViewSlot = 0; historyViewSlot < PresentationResourceKey::kMaxViews; ++historyViewSlot) {
                if (hdr->hdrTarget(frameSlot, historyViewSlot).image == VK_NULL_HANDLE)
                    throw std::invalid_argument("procedural temporal prime requires every HDR image");
            }
        }
        for (std::uint32_t frameSlot = 0; frameSlot < m_config.framesInFlight; ++frameSlot) {
            for (std::uint32_t historyViewSlot = 0; historyViewSlot < PresentationResourceKey::kMaxViews; ++historyViewSlot) {
                auto& barrier = m_temporalPrimeBarriers[temporalIndex(frameSlot, historyViewSlot)];
                barrier = {};
                barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                barrier.srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
                barrier.srcAccessMask = VK_ACCESS_2_NONE;
                barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                barrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.image = hdr->hdrTarget(frameSlot, historyViewSlot).image;
                barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            }
        }
        m_temporalBarrierGeneration = view.targetGeneration;
        m_temporalBarrierOwner = hdr;
    }
    auto& draw = m_geometryDraws.at(index);
    draw = {key, view.targetGeneration, view.viewSet, payload.descriptorSet,
            m_temporalDescriptorSets[index], targets.color, targets.depth,
            plan.writeNormalGBuffer ? targets.normal : FrameImageTarget{},
            plan.writeVelocityBuffer ? targets.velocity : FrameImageTarget{},
            {previous.image, previous.view}, extent, offset,
            plan.writeNormalGBuffer, plan.writeVelocityBuffer,
            payload.pushConstantSize, payload.pushConstants};
    m_geometryDrawSealed[index] = true;
    return draw;
}

void ProceduralWorldPass::execute(VkCommandBuffer cmd, const PreparedGeometryDraw& draw) {
    if (draw.producerSet != VK_NULL_HANDLE &&
        !ProceduralPayload::validPushConstantSize(draw.pushConstantSize)) {
        throw std::invalid_argument("Procedural push constant size must be at most 128 bytes and a multiple of 4");
    }
    if (!m_geometryReady) throw std::logic_error("procedural geometry must be prepared before recording");
    const auto historyIndex = draw.key.index(m_config.framesInFlight);
    if (cmd == VK_NULL_HANDLE || historyIndex >= m_geometryDraws.size() ||
        &draw != &m_geometryDraws[historyIndex] || !m_geometryDrawSealed[historyIndex] ||
        draw.targetGeneration == 0 || draw.targetGeneration != m_temporalBarrierGeneration ||
        draw.viewSet == VK_NULL_HANDLE || draw.producerSet == VK_NULL_HANDLE ||
        draw.temporalSet == VK_NULL_HANDLE || draw.temporalSet != m_temporalDescriptorSets[historyIndex] ||
        !draw.hdrTarget.valid() || !draw.depthTarget.valid() || !draw.previousHdr.valid() ||
        (draw.writeNormalGBuffer && !draw.normalTarget.valid()) ||
        (draw.writeVelocityBuffer && (!draw.writeNormalGBuffer || !draw.velocityTarget.valid())) ||
        (draw.writeNormalGBuffer && draw.writeVelocityBuffer != m_config.velocityBufferRequired) ||
        draw.extent.width == 0 || draw.extent.height == 0 || draw.offset.x != 0 || draw.offset.y != 0) {
        throw std::invalid_argument("procedural geometry draw is not a sealed matching declaration");
    }
    constexpr std::uint32_t kExperimentMistStage = 0x4D495354U;
    std::uint32_t stageMask = 0U, colorEffect = 0U;
    if (draw.pushConstantSize >= 76U) std::memcpy(&stageMask, draw.pushConstants.data() + 72U, sizeof(stageMask));
    if (draw.pushConstantSize >= 72U) std::memcpy(&colorEffect, draw.pushConstants.data() + 68U, sizeof(colorEffect));
    std::uint32_t activeFractalType = (colorEffect & 8) ? 3 : (colorEffect & 4) ? 2 : (colorEffect & 2) ? 1 : 0;
    auto& pipelines = draw.writeNormalGBuffer ? m_pipelinesGBuffer : m_pipelines;
    if (activeFractalType >= pipelines.size()) activeFractalType = 0;
    vk::Pipeline* activePipeline = stageMask == kExperimentMistStage
        ? (draw.writeNormalGBuffer ? m_mistPipelineGBuffer.get() : m_mistPipeline.get())
        : (pipelines.empty() ? nullptr : pipelines[activeFractalType].get());
    if (!activePipeline) throw std::logic_error("procedural geometry pipeline was not prepared");

    std::array<VkRenderingAttachmentInfo, 3> colorAtts{};
    const std::array<VkImageView, 3> views{draw.hdrTarget.view, draw.normalTarget.view, draw.velocityTarget.view};
    const std::uint32_t colorCount = draw.writeVelocityBuffer ? 3U : draw.writeNormalGBuffer ? 2U : 1U;
    for (std::uint32_t i = 0; i < colorCount; ++i) {
        colorAtts[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        colorAtts[i].imageView = views[i];
        colorAtts[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorAtts[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        colorAtts[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    VkRenderingAttachmentInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    depth.imageView = draw.depthTarget.view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering.renderArea = {draw.offset, draw.extent};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = colorCount;
    rendering.pColorAttachments = colorAtts.data();
    rendering.pDepthAttachment = &depth;

    if (!m_temporalPrimed) {
        m_temporalPrimed = true;
        VkDependencyInfo dep{};
        dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.imageMemoryBarrierCount = static_cast<std::uint32_t>(m_temporalPrimeBarriers.size());
        dep.pImageMemoryBarriers = m_temporalPrimeBarriers.data();
        vkCmdPipelineBarrier2(cmd, &dep);
    }
    vkCmdBeginRendering(cmd, &rendering);
    activePipeline->bindAndSetViewport(cmd, draw.extent, draw.offset);
    const VkImageView prevImageView = draw.previousHdr.view;
    if (m_boundTemporalViews[historyIndex] != prevImageView) {
        VkDescriptorImageInfo info{m_temporalSampler, prevImageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = draw.temporalSet;
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &info;
        vkUpdateDescriptorSets(m_ctx->device().logical(), 1, &write, 0, nullptr);
        m_boundTemporalViews[historyIndex] = prevImageView;
    }
    const std::array<VkDescriptorSet, 3> sets{draw.viewSet, draw.producerSet, draw.temporalSet};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, activePipeline->layout(),
                            0, static_cast<std::uint32_t>(sets.size()), sets.data(), 0, nullptr);
    if (draw.pushConstantSize > 0)
        vkCmdPushConstants(cmd, activePipeline->layout(), VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           draw.pushConstantSize, draw.pushConstants.data());
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);
}

void ProceduralWorldPass::computeRayEndpoints(
    const math::mat4& invViewProj,
    const math::vec2& ndc,
    math::vec3& outNearWorld,
    math::vec3& outFarWorld) noexcept {
    const math::vec4 clipNear(ndc.x, ndc.y, 0.0f, 1.0f);
    const math::vec4 clipFar(ndc.x, ndc.y, 1.0f, 1.0f);

    const math::vec4 worldNearHomogeneous = invViewProj * clipNear;
    const math::vec4 worldFarHomogeneous = invViewProj * clipFar;

    const float invNearW = (std::abs(worldNearHomogeneous.w) > 1.0e-7f)
        ? (1.0f / worldNearHomogeneous.w) : 1.0f;
    const float invFarW = (std::abs(worldFarHomogeneous.w) > 1.0e-7f)
        ? (1.0f / worldFarHomogeneous.w) : 1.0f;

    outNearWorld = math::vec3(worldNearHomogeneous) * invNearW;
    outFarWorld = math::vec3(worldFarHomogeneous) * invFarW;
}

bool ProceduralWorldPass::unprojectScreenRay(
    const math::mat4& view,
    const math::mat4& proj,
    const math::vec2& screenNdc,
    math::vec3& outRayOrigin,
    math::vec3& outRayDir) noexcept {
    const math::mat4 viewProj = proj * view;
    const float det = glm::determinant(viewProj);
    if (std::abs(det) < 1.0e-9f) {
        return false;
    }
    const math::mat4 invViewProj = glm::inverse(viewProj);
    math::vec3 farWorld(0.0f);
    computeRayEndpoints(invViewProj, screenNdc, outRayOrigin, farWorld);

    const math::vec3 delta = farWorld - outRayOrigin;
    const float len = glm::length(delta);
    if (len > 1.0e-6f) {
        outRayDir = delta / len;
    } else {
        outRayDir = math::vec3(0.0f, 0.0f, -1.0f);
    }
    return true;
}

} // namespace mgfx
