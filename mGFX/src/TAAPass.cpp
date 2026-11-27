#include "TAAPass.h"
#include "mgfx/pbr/TAAUniformPacker.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/ShaderVariant.h"
#include <stdexcept>
#include <array>
#include <algorithm>
#include <limits>
#include <utility>

namespace mgfx {

namespace {
void requireUniformTaaShape(const SceneTargetShape& shape) {
    if (!shape.valid()) throw std::invalid_argument("TAAPass requires a valid view shape");
    const auto first = shape.extent(0);
    for (std::uint32_t view = 1; view < shape.viewCount; ++view) {
        const auto extent = shape.extent(view);
        if (extent.width != first.width || extent.height != first.height) {
            throw std::invalid_argument("TAAPass requires equal view extents");
        }
    }
}

std::uint32_t taaResourceCount(std::uint32_t framesInFlight, TemporalDepthHistoryMode mode) {
    const auto sampledCount = separateTemporalExpectedDepth(mode) ? 6u :
        temporalDepthHistoryEnabled(mode) ? 5u : 4u;
    const auto maxFrames = std::numeric_limits<std::uint32_t>::max() /
        PresentationResourceKey::kMaxViews / sampledCount;
    if (framesInFlight == 0 || framesInFlight > maxFrames) {
        throw std::invalid_argument("TAAPass requires a valid frame ring capacity");
    }
    return framesInFlight * PresentationResourceKey::kMaxViews;
}

void requireHistoryDepthFormat(vk::Context& ctx, VkExtent2D extent) {
    constexpr VkFormat format = VK_FORMAT_R32_SFLOAT;
    constexpr VkImageUsageFlags usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    constexpr VkFormatFeatureFlags required =
        VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    VkFormatProperties formatProperties{};
    vkGetPhysicalDeviceFormatProperties(ctx.device().physical(), format, &formatProperties);
    VkImageFormatProperties imageProperties{};
    if ((formatProperties.optimalTilingFeatures & required) != required ||
        vkGetPhysicalDeviceImageFormatProperties(ctx.device().physical(), format, VK_IMAGE_TYPE_2D,
            VK_IMAGE_TILING_OPTIMAL, usage, 0, &imageProperties) != VK_SUCCESS ||
        extent.width > imageProperties.maxExtent.width || extent.height > imageProperties.maxExtent.height ||
        imageProperties.maxExtent.depth < 1 || imageProperties.maxMipLevels < 1 ||
        imageProperties.maxArrayLayers < 1 || imageProperties.maxResourceSize == 0 ||
        !(imageProperties.sampleCounts & VK_SAMPLE_COUNT_1_BIT)) {
        throw std::runtime_error("TAAPass requires sampled and storage R32F history at the target extent");
    }
}

void requireDepthTaaLimits(vk::Context& ctx, VkExtent2D extent,
                           TemporalDepthHistoryMode mode) {
    const auto& limits = ctx.device().properties().limits;
    const std::uint32_t sampled = separateTemporalExpectedDepth(mode) ? 6u : 5u;
    constexpr std::uint32_t storage = 2u;
    const auto groupsX = extent.width / 8u + (extent.width % 8u != 0u);
    const auto groupsY = extent.height / 8u + (extent.height % 8u != 0u);
    if (limits.maxBoundDescriptorSets < 1u ||
        limits.maxPerStageDescriptorSamplers < sampled ||
        limits.maxPerStageDescriptorSampledImages < sampled ||
        limits.maxDescriptorSetSamplers < sampled ||
        limits.maxDescriptorSetSampledImages < sampled ||
        limits.maxPerStageDescriptorStorageImages < storage ||
        limits.maxDescriptorSetStorageImages < storage ||
        limits.maxPerStageResources < sampled + storage ||
        limits.maxComputeWorkGroupInvocations < 64u ||
        limits.maxComputeWorkGroupSize[0] < 8u || limits.maxComputeWorkGroupSize[1] < 8u ||
        limits.maxComputeWorkGroupSize[2] < 1u ||
        groupsX > limits.maxComputeWorkGroupCount[0] ||
        groupsY > limits.maxComputeWorkGroupCount[1] ||
        limits.maxComputeWorkGroupCount[2] < 1u) {
        throw std::runtime_error("TAAPass depth history exceeds descriptor or compute limits");
    }
}

SceneTargetShape uniformTaaShape(VkExtent2D extent, std::uint32_t viewCount) {
    SceneTargetShape shape{};
    shape.viewCount = viewCount;
    for (auto& viewExtent : shape.viewExtents) viewExtent = extent;
    return shape;
}
}

TAAPass::TAAPass(vk::Context* ctx, bool depthHistory)
    : TAAPass(ctx, depthHistory ? TemporalDepthHistoryMode::PackedMotion :
                                 TemporalDepthHistoryMode::Disabled) {}

TAAPass::TAAPass(vk::Context* ctx, TemporalDepthHistoryMode depthHistoryMode)
    : m_ctx(ctx), m_depthHistoryMode(depthHistoryMode) {
    if (!validTemporalDepthHistoryMode(depthHistoryMode))
        throw std::invalid_argument("TAAPass received invalid temporal depth history mode");
    if (temporalDepthHistoryEnabled(depthHistoryMode) && !temporalDepthHistoryBuilt())
        throw std::invalid_argument("TAAPass depth history requires MGFX_ENABLE_DEPTH_TAA=ON");
}

TAAPass::~TAAPass() {
    destroy();
    auto dev = m_ctx->device().logical();
    if (m_sampler) { vkDestroySampler(dev, m_sampler, nullptr); m_sampler = VK_NULL_HANDLE; }
    m_pipeline.reset();
    if (m_setLayout) { vkDestroyDescriptorSetLayout(dev, m_setLayout, nullptr); m_setLayout = VK_NULL_HANDLE; }
    if (m_descPool) { vkDestroyDescriptorPool(dev, m_descPool, nullptr); m_descPool = VK_NULL_HANDLE; }
}

void TAAPass::cleanTarget(Target& target) noexcept {
    if (m_ctx) {
        auto dev = m_ctx->device().logical();
        if (target.view)   vkDestroyImageView(dev, target.view, nullptr);
        if (target.image)  vkDestroyImage(dev, target.image, nullptr);
        if (target.memory) m_ctx->freeMemory(target.memory);
    }
    target = {};
}

void TAAPass::destroyGeneration(TargetGeneration& generation) noexcept {
    for (auto& target : generation.historyTargets) cleanTarget(target);
    for (auto& target : generation.historyDepthTargets) cleanTarget(target);
    for (auto& target : generation.resolvedTargets) cleanTarget(target);
}

void TAAPass::discardPreparedTargets() noexcept {
    if (!m_preparedTargets) return;
    destroyGeneration(*m_preparedTargets);
    m_preparedTargets.reset();
}

void TAAPass::destroy() {
    m_shaderArtifacts = {};
    discardPreparedTargets();
    for (auto& target : m_historyTargets) cleanTarget(target);
    for (auto& target : m_historyDepthTargets) cleanTarget(target);
    for (auto& target : m_resolvedTargets) cleanTarget(target);
    cleanTarget(m_zeroVelocityFallback);
    m_boundVelocityView = VK_NULL_HANDLE;
    m_historyTargets.clear();
    m_historyDepthTargets.clear();
    m_resolvedTargets.clear();
    m_historyInitialized = {};
    m_boundDescriptors.assign(m_descriptorSets.size(), DescriptorBindingState{});
    m_acceptedHistory.clear();
    m_pendingHistory.clear();
    m_legacyPrepared.clear();
    m_temporalUncertain = false;
    m_targetShape = {};
    m_extent = {0, 0};
    m_framesInFlight = 0;
}

void TAAPass::allocImage(Target& target, VkExtent2D extent, VkFormat fmt,
                         VkImageUsageFlags usage) {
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

    VK_CHECK(vkCreateImage(dev, &ici, nullptr, &target.image));

    VkMemoryRequirements memReq{};
    vkGetImageMemoryRequirements(dev, target.image, &memReq);

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = memReq.size;
    mai.memoryTypeIndex = vk::findMemoryType(
        m_ctx->device().memoryProps(), memReq.memoryTypeBits,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    VK_CHECK(m_ctx->allocateMemory(&mai, nullptr, &target.memory));
    VK_CHECK(vkBindImageMemory(dev, target.image, target.memory, 0));

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = target.image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = fmt;
    ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    ivci.subresourceRange.baseMipLevel = 0;
    ivci.subresourceRange.levelCount = 1;
    ivci.subresourceRange.baseArrayLayer = 0;
    ivci.subresourceRange.layerCount = 1;
    VK_CHECK(vkCreateImageView(dev, &ivci, nullptr, &target.view));
    target.extent = extent;
}

void TAAPass::initialize(VkExtent2D extent, std::uint32_t framesInFlight) {
    initialize(uniformTaaShape(extent, PresentationResourceKey::kMaxViews), framesInFlight);
}

void TAAPass::initialize(const SceneTargetShape& targetShape, std::uint32_t framesInFlight) {
    if (m_initializationAttempted) {
        throw std::logic_error("TAAPass: initialization requires a new owner");
    }
    requireUniformTaaShape(targetShape);
    const std::uint32_t resourceCount = taaResourceCount(framesInFlight, m_depthHistoryMode);
    if (temporalDepthHistoryEnabled(m_depthHistoryMode)) {
        requireDepthTaaLimits(*m_ctx, targetShape.extent(0), m_depthHistoryMode);
        requireHistoryDepthFormat(*m_ctx, targetShape.extent(0));
    }
    // Preflight errors are correctable; native preparation is one-shot.
    m_initializationAttempted = true;
    auto dev = m_ctx->device().logical();

    {
        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = temporalDepthHistoryEnabled(m_depthHistoryMode) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        sci.minFilter = temporalDepthHistoryEnabled(m_depthHistoryMode) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VK_CHECK(vkCreateSampler(dev, &sci, nullptr, &m_sampler));
    }

    {
        std::array<VkDescriptorSetLayoutBinding, 8> bindings{};
        // Input HDR
        bindings[0].binding = 0;
        bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[0].descriptorCount = 1;
        bindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        // Input Velocity
        bindings[1].binding = 1;
        bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[1].descriptorCount = 1;
        bindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        // History Target (read)
        bindings[2].binding = 2;
        bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[2].descriptorCount = 1;
        bindings[2].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        // Output Target (write)
        bindings[3].binding = 3;
        bindings[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        bindings[3].descriptorCount = 1;
        bindings[3].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        // Input Depth
        bindings[4].binding = 4;
        bindings[4].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[4].descriptorCount = 1;
        bindings[4].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        if (temporalDepthHistoryEnabled(m_depthHistoryMode)) {
            bindings[5] = {5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
            bindings[6] = {6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        }
        if (separateTemporalExpectedDepth(m_depthHistoryMode))
            bindings[7] = {7, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};

        VkDescriptorSetLayoutCreateInfo lci{};
        lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        lci.bindingCount = separateTemporalExpectedDepth(m_depthHistoryMode) ? 8u :
            temporalDepthHistoryEnabled(m_depthHistoryMode) ? 7u : 5u;
        lci.pBindings = bindings.data();
        VK_CHECK(vkCreateDescriptorSetLayout(dev, &lci, nullptr, &m_setLayout));
    }

    {
        VkDescriptorPoolSize poolSizes[] = {
            { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, resourceCount *
                (separateTemporalExpectedDepth(m_depthHistoryMode) ? 6u :
                 temporalDepthHistoryEnabled(m_depthHistoryMode) ? 5u : 4u) },
            { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, resourceCount *
                (temporalDepthHistoryEnabled(m_depthHistoryMode) ? 2u : 1u) }
        };
        VkDescriptorPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        poolInfo.poolSizeCount = 2;
        poolInfo.pPoolSizes = poolSizes;
        poolInfo.maxSets = resourceCount;
        VK_CHECK(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &m_descPool));

        VkDescriptorSetAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocInfo.descriptorPool = m_descPool;
        allocInfo.descriptorSetCount = resourceCount;
        allocInfo.pSetLayouts = &m_setLayout;
        m_descriptorSets.resize(resourceCount);
        m_boundDescriptors.assign(resourceCount, DescriptorBindingState{});
        std::vector<VkDescriptorSetLayout> layouts(resourceCount, m_setLayout);
        allocInfo.pSetLayouts = layouts.data();
        VK_CHECK(vkAllocateDescriptorSets(dev, &allocInfo, m_descriptorSets.data()));
    }

    CommittedShaderArtifacts artifacts;
    {
        vk::Pipeline::ComputeCreateInfo cpci{};
        cpci.computeShaderPath = !temporalDepthHistoryEnabled(m_depthHistoryMode) ?
            "shaders/taa.comp.spv" : separateTemporalExpectedDepth(m_depthHistoryMode) ?
            vk::shaderVariantPath("shaders/taa_depth.comp", {{"MGFX_TEMPORAL_SEPARATE_DEPTH", "1"}}) :
            "shaders/taa_depth.comp.spv";
        artifacts.pipelineCount = 1;
        artifacts.paths = {cpci.computeShaderPath};
        cpci.setLayouts = { m_setLayout };
        m_pipeline = std::make_unique<vk::Pipeline>(*m_ctx, cpci);
    }

    recreateTargetsIfNeeded(targetShape, framesInFlight);
    m_acceptedHistory.assign(PresentationResourceKey::kMaxViews, {});
    m_pendingHistory.assign(static_cast<std::size_t>(m_framesInFlight) * PresentationResourceKey::kMaxViews, {});
    m_legacyPrepared.assign(m_pendingHistory.size(), false);

    if (m_zeroVelocityFallback.image == VK_NULL_HANDLE) {
        allocImage(m_zeroVelocityFallback, {1, 1}, VK_FORMAT_R16G16_SFLOAT,
                   VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    }
    m_shaderArtifacts = std::move(artifacts);
}

CommittedShaderArtifacts TAAPass::shaderArtifacts() const {
    return m_shaderArtifacts;
}

void TAAPass::requireSettledTemporalWork() const {
    if (m_temporalUncertain || std::any_of(m_pendingHistory.begin(), m_pendingHistory.end(),
            [](const PendingHistoryFrame& pending) { return pending.valid; }) ||
        std::any_of(m_legacyPrepared.begin(), m_legacyPrepared.end(), [](bool prepared) { return prepared; })) {
        throw std::logic_error("TAAPass target refresh requires settled temporal work");
    }
}

bool TAAPass::prepareTargetsIfNeeded(VkExtent2D extent, std::uint32_t framesInFlight) {
    if (extent.width == 0 || extent.height == 0) {
        requireSettledTemporalWork();
        discardPreparedTargets();
        return false;
    }
    const auto viewCount = m_targetShape.valid() ? m_targetShape.viewCount :
        PresentationResourceKey::kMaxViews;
    return prepareTargetsIfNeeded(uniformTaaShape(extent, viewCount), framesInFlight);
}

bool TAAPass::prepareTargetsIfNeeded(const SceneTargetShape& targetShape,
                                     std::uint32_t framesInFlight) {
    requireSettledTemporalWork();
    requireUniformTaaShape(targetShape);
    const std::uint32_t resourceCount = taaResourceCount(framesInFlight, m_depthHistoryMode);
    if (temporalDepthHistoryEnabled(m_depthHistoryMode)) {
        requireDepthTaaLimits(*m_ctx, targetShape.extent(0), m_depthHistoryMode);
        requireHistoryDepthFormat(*m_ctx, targetShape.extent(0));
    }
    discardPreparedTargets();
    if (!m_descriptorSets.empty() && m_descriptorSets.size() != resourceCount) {
        throw std::runtime_error(
            "TAAPass target refresh cannot change frames-in-flight without rebuilding descriptor capacity");
    }

    auto allReady = [&targetShape](const std::vector<Target>& targets, bool history) {
        for (std::size_t i = 0; i < targets.size(); ++i) {
            const auto& target = targets[i];
            const auto view = static_cast<std::uint32_t>(history ? i / 2u :
                                                        i % PresentationResourceKey::kMaxViews);
            const auto expected = targetShape.storageExtent(view);
            if (target.image == VK_NULL_HANDLE || target.memory == VK_NULL_HANDLE ||
                target.view == VK_NULL_HANDLE ||
                target.extent.width != expected.width || target.extent.height != expected.height) return false;
        }
        return true;
    };

    const bool liveReady =
        m_targetShape == targetShape &&
        m_framesInFlight == framesInFlight &&
        m_historyTargets.size() == static_cast<std::size_t>(PresentationResourceKey::kMaxViews) * 2u &&
        m_historyDepthTargets.size() == (temporalDepthHistoryEnabled(m_depthHistoryMode) ?
            static_cast<std::size_t>(PresentationResourceKey::kMaxViews) * 2u : 0u) &&
        m_resolvedTargets.size() == resourceCount &&
        allReady(m_historyTargets, true) && allReady(m_historyDepthTargets, true) &&
        allReady(m_resolvedTargets, false);
    if (liveReady) return false;

    auto pending = std::make_unique<TargetGeneration>();
    pending->extent = targetShape.extent(0);
    pending->targetShape = targetShape;
    pending->framesInFlight = framesInFlight;
    pending->historyTargets.resize(static_cast<std::size_t>(PresentationResourceKey::kMaxViews) * 2u);
    if (temporalDepthHistoryEnabled(m_depthHistoryMode))
        pending->historyDepthTargets.resize(pending->historyTargets.size());
    pending->resolvedTargets.resize(resourceCount);

    try {
        for (std::size_t i = 0; i < pending->historyTargets.size(); ++i) {
            allocImage(pending->historyTargets[i], targetShape.storageExtent(static_cast<std::uint32_t>(i / 2u)),
                       VK_FORMAT_R16G16B16A16_SFLOAT,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                           VK_IMAGE_USAGE_SAMPLED_BIT |
                           VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        }
        for (std::size_t i = 0; i < pending->historyDepthTargets.size(); ++i) {
            allocImage(pending->historyDepthTargets[i], targetShape.storageExtent(static_cast<std::uint32_t>(i / 2u)),
                       VK_FORMAT_R32_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        }
        for (std::uint32_t i = 0; i < resourceCount; ++i) {
            allocImage(pending->resolvedTargets[i], targetShape.storageExtent(i % PresentationResourceKey::kMaxViews),
                       VK_FORMAT_R16G16B16A16_SFLOAT,
                       VK_IMAGE_USAGE_STORAGE_BIT |
                           VK_IMAGE_USAGE_SAMPLED_BIT |
                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        }
    } catch (...) {
        destroyGeneration(*pending);
        throw;
    }

    m_preparedTargets = std::move(pending);
    return true;
}

void TAAPass::commitPreparedTargets() noexcept {
    if (!m_preparedTargets) return;

    TargetGeneration& pending = *m_preparedTargets;
    const VkExtent2D oldExtent = m_extent;
    const std::uint32_t oldFramesInFlight = m_framesInFlight;
    m_extent = pending.extent;
    m_framesInFlight = pending.framesInFlight;
    pending.extent = oldExtent;
    pending.framesInFlight = oldFramesInFlight;
    std::swap(m_targetShape, pending.targetShape);

    m_historyTargets.swap(pending.historyTargets);
    m_historyDepthTargets.swap(pending.historyDepthTargets);
    m_resolvedTargets.swap(pending.resolvedTargets);
    m_historyInitialized = {};
    std::fill(m_acceptedHistory.begin(), m_acceptedHistory.end(), AcceptedHistoryState{});
    std::fill(m_legacyPrepared.begin(), m_legacyPrepared.end(), false);
    std::fill(m_boundDescriptors.begin(), m_boundDescriptors.end(), DescriptorBindingState{});

    destroyGeneration(pending);
    m_preparedTargets.reset();
}

void TAAPass::recreateTargetsIfNeeded(VkExtent2D extent, std::uint32_t framesInFlight) {
    if (prepareTargetsIfNeeded(extent, framesInFlight)) {
        commitPreparedTargets();
    }

}

void TAAPass::prepareView(std::uint32_t frameIndex, std::uint32_t viewSlot,
                          VkImageView hdrImageView, VkImageView velocityImageView,
                          VkImageView depthImageView) {
    if (temporalDepthHistoryEnabled(m_depthHistoryMode)) {
        throw std::logic_error("TAAPass depth history requires a tracked temporal resolve");
    }
    if (m_temporalUncertain || m_preparedTargets || frameIndex >= m_framesInFlight ||
        viewSlot >= m_targetShape.viewCount || hdrImageView == VK_NULL_HANDLE) {
        throw std::invalid_argument("TAAPass cold resolve has invalid frame or input");
    }
    const auto index = key(frameIndex, viewSlot);
    if (index >= m_pendingHistory.size() || m_pendingHistory[index].valid) {
        throw std::logic_error("TAAPass frame slot already has temporal work");
    }
    // Compatibility callers cannot prove a predecessor. Bind valid placeholders
    // and execute a cold resolve with no history read or history image write.
    updateDescriptors(frameIndex, viewSlot, hdrImageView, velocityImageView,
                      depthImageView, hdrImageView);
    m_legacyPrepared[index] = true;
}

TAAPass::PreparedView TAAPass::prepareView(
        std::uint32_t frameIndex, std::uint32_t viewSlot,
        std::uint64_t renderSequence, std::uint64_t targetGeneration,
        bool viewHistoryValid, bool contentHistoryReusable,
        VkImageView hdrImageView, VkImageView velocityImageView,
        VkImageView depthImageView, VkImageView expectedPreviousDepthView) {
    if (m_temporalUncertain || m_preparedTargets || frameIndex >= m_framesInFlight ||
        viewSlot >= m_targetShape.viewCount || renderSequence == 0 ||
        targetGeneration == 0 || hdrImageView == VK_NULL_HANDLE) {
        throw std::invalid_argument("TAAPass received invalid temporal identity or input");
    }
    const auto index = key(frameIndex, viewSlot);
    if (index >= m_pendingHistory.size() || m_pendingHistory[index].valid) {
        throw std::logic_error("TAAPass frame slot already has temporal work");
    }
    const bool depthHistory = temporalDepthHistoryEnabled(m_depthHistoryMode);
    if (depthHistory && (velocityImageView == VK_NULL_HANDLE || depthImageView == VK_NULL_HANDLE ||
        (separateTemporalExpectedDepth(m_depthHistoryMode) && expectedPreviousDepthView == VK_NULL_HANDLE))) {
        throw std::invalid_argument("TAAPass depth-qualified resolve requires complete observations");
    }
    const std::uint32_t writeIndex = static_cast<std::uint32_t>((renderSequence - 1u) & 1u);
    const std::uint32_t priorIndex = writeIndex ^ 1u;
    const auto& accepted = m_acceptedHistory[viewSlot];
    const bool usableInputs = velocityImageView != VK_NULL_HANDLE && depthImageView != VK_NULL_HANDLE;
    const bool useHistory = usableInputs && viewHistoryValid && contentHistoryReusable &&
        accepted.valid && accepted.reusable && renderSequence > 1 &&
        accepted.renderSequence == renderSequence - 1u &&
        accepted.targetGeneration == targetGeneration && m_historyInitialized[viewSlot][priorIndex];
    const auto& current = m_historyTargets[historyKey(viewSlot, writeIndex)];
    const auto& prior = m_historyTargets[historyKey(viewSlot, priorIndex)];
    const auto* currentDepth = depthHistory ? &m_historyDepthTargets[historyKey(viewSlot, writeIndex)] : nullptr;
    const auto* priorDepth = depthHistory ? &m_historyDepthTargets[historyKey(viewSlot, priorIndex)] : nullptr;
    updateDescriptors(frameIndex, viewSlot, hdrImageView, velocityImageView, depthImageView,
                      useHistory ? prior.view : hdrImageView,
                      depthHistory ? (useHistory ? priorDepth->view : depthImageView) : VK_NULL_HANDLE,
                      depthHistory ? currentDepth->view : VK_NULL_HANDLE, expectedPreviousDepthView);
    m_pendingHistory[index] = {
        .renderSequence = renderSequence,
        .targetGeneration = targetGeneration,
        .writeIndex = writeIndex,
        .reusable = contentHistoryReusable && usableInputs,
        .valid = true,
        .useHistory = useHistory,
        .currentInitialized = m_historyInitialized[viewSlot][writeIndex],
    };
    m_legacyPrepared[index] = false;
    return {useHistory ? prior.image : VK_NULL_HANDLE, current.image, useHistory,
            m_historyInitialized[viewSlot][writeIndex],
            depthHistory && useHistory ? priorDepth->image : VK_NULL_HANDLE,
            depthHistory ? currentDepth->image : VK_NULL_HANDLE};
}

void TAAPass::updateDescriptors(std::uint32_t frameIndex, std::uint32_t viewSlot,
                                VkImageView hdrImageView, VkImageView velocityImageView,
                                VkImageView depthImageView, VkImageView historyView,
                                VkImageView historyDepthView, VkImageView outputDepthView,
                                VkImageView expectedPreviousDepthView) {
    auto dev = m_ctx->device().logical();
    const std::size_t resourceIndex = key(frameIndex, viewSlot);
    const auto& resolved = m_resolvedTargets[resourceIndex];
    // Placeholder descriptors are valid even when the cold branch does not read them.
    const VkImageView effectiveVelocity = velocityImageView != VK_NULL_HANDLE ? velocityImageView : hdrImageView;
    const VkImageView effectiveDepth = depthImageView != VK_NULL_HANDLE ? depthImageView : hdrImageView;
    m_boundVelocityView = effectiveVelocity;
    const DescriptorBindingState desiredBinding{
        hdrImageView,
        effectiveVelocity,
        historyView,
        resolved.view,
        effectiveDepth,
        historyDepthView,
        outputDepthView,
        expectedPreviousDepthView,
    };
    if (resourceIndex >= m_boundDescriptors.size() ||
        m_boundDescriptors[resourceIndex] != desiredBinding) {
        VkDescriptorImageInfo hdrInfo{ m_sampler, hdrImageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo velInfo{ m_sampler, effectiveVelocity, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo histInfo{ m_sampler, historyView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo outInfo{ VK_NULL_HANDLE, resolved.view, VK_IMAGE_LAYOUT_GENERAL };
        VkDescriptorImageInfo depthInfo{ m_sampler, effectiveDepth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo historyDepthInfo{ m_sampler, historyDepthView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo outputDepthInfo{ VK_NULL_HANDLE, outputDepthView, VK_IMAGE_LAYOUT_GENERAL };
        VkDescriptorImageInfo expectedDepthInfo{ m_sampler, expectedPreviousDepthView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };

        std::array<VkWriteDescriptorSet, 8> writes{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = m_descriptorSets[resourceIndex];
        writes[0].dstBinding = 0;
        writes[0].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[0].pImageInfo = &hdrInfo;

        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = m_descriptorSets[resourceIndex];
        writes[1].dstBinding = 1;
        writes[1].descriptorCount = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[1].pImageInfo = &velInfo;

        writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[2].dstSet = m_descriptorSets[resourceIndex];
        writes[2].dstBinding = 2;
        writes[2].descriptorCount = 1;
        writes[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[2].pImageInfo = &histInfo;

        writes[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[3].dstSet = m_descriptorSets[resourceIndex];
        writes[3].dstBinding = 3;
        writes[3].descriptorCount = 1;
        writes[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        writes[3].pImageInfo = &outInfo;
        
        writes[4].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[4].dstSet = m_descriptorSets[resourceIndex];
        writes[4].dstBinding = 4;
        writes[4].descriptorCount = 1;
        writes[4].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[4].pImageInfo = &depthInfo;

        if (temporalDepthHistoryEnabled(m_depthHistoryMode)) {
            writes[5].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[5].dstSet = m_descriptorSets[resourceIndex];
            writes[5].dstBinding = 5;
            writes[5].descriptorCount = 1;
            writes[5].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[5].pImageInfo = &historyDepthInfo;
            writes[6].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[6].dstSet = m_descriptorSets[resourceIndex];
            writes[6].dstBinding = 6;
            writes[6].descriptorCount = 1;
            writes[6].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            writes[6].pImageInfo = &outputDepthInfo;
        }
        if (separateTemporalExpectedDepth(m_depthHistoryMode)) {
            writes[7].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[7].dstSet = m_descriptorSets[resourceIndex];
            writes[7].dstBinding = 7;
            writes[7].descriptorCount = 1;
            writes[7].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[7].pImageInfo = &expectedDepthInfo;
        }
        const auto writeCount = separateTemporalExpectedDepth(m_depthHistoryMode) ? 8u :
            temporalDepthHistoryEnabled(m_depthHistoryMode) ? 7u : 5u;
        vkUpdateDescriptorSets(dev, writeCount, writes.data(), 0, nullptr);
        if (resourceIndex < m_boundDescriptors.size()) {
            m_boundDescriptors[resourceIndex] = desiredBinding;
        }
    }
}

void TAAPass::recordDispatch(VkCommandBuffer cmd, std::uint32_t frameIndex,
                             std::uint32_t viewSlot) {
    if (m_temporalUncertain || frameIndex >= m_framesInFlight ||
        viewSlot >= m_targetShape.viewCount) {
        throw std::logic_error("TAAPass cannot record this temporal frame");
    }
    const std::size_t resourceIndex = key(frameIndex, viewSlot);
    auto& pending = m_pendingHistory[resourceIndex];
    const bool tracked = pending.valid && !pending.bypass;
    if ((tracked && pending.historyWritten) || (!tracked && !m_legacyPrepared[resourceIndex])) {
        throw std::logic_error("TAAPass requires one prepared resolve");
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline->handle());
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline->layout(),
                            0, 1, &m_descriptorSets[resourceIndex], 0, nullptr);
    const std::uint32_t useHistory = tracked && pending.useHistory ? 1u : 0u;
    vkCmdPushConstants(cmd, m_pipeline->layout(), VK_SHADER_STAGE_COMPUTE_BIT,
                       0, sizeof(useHistory), &useHistory);
    std::uint32_t groupsX = 0u, groupsY = 0u;
    const auto extent = m_targetShape.extent(viewSlot);
    pbr::computeTAADispatchGroups(extent.width, extent.height, groupsX, groupsY);
    vkCmdDispatch(cmd, groupsX, groupsY, 1);
    m_legacyPrepared[resourceIndex] = false;
    if (!tracked) return; // Legacy cold output remains GENERAL for the graph.

    // The graph has transitioned the chosen history destination to TRANSFER_DST.
    // The callback owns these exit transitions and declares them to the graph.
    auto& resolved = m_resolvedTargets[resourceIndex];
    auto& current = m_historyTargets[historyKey(viewSlot, pending.writeIndex)];
    VkImageMemoryBarrier2 resolvedBarrier{};
    resolvedBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    resolvedBarrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    resolvedBarrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
    resolvedBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    resolvedBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    resolvedBarrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    resolvedBarrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    resolvedBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    resolvedBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    resolvedBarrier.image = resolved.image;
    resolvedBarrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo resolvedDependency{};
    resolvedDependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    resolvedDependency.imageMemoryBarrierCount = 1;
    resolvedDependency.pImageMemoryBarriers = &resolvedBarrier;
    vkCmdPipelineBarrier2(cmd, &resolvedDependency);

    VkImageCopy region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {extent.width, extent.height, 1};
    vkCmdCopyImage(cmd, resolved.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   current.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    VkImageMemoryBarrier2 historyBarrier{};
    historyBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    historyBarrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    historyBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    historyBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    historyBarrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    historyBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    historyBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    historyBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    historyBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    historyBarrier.image = current.image;
    historyBarrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo historyDependency{};
    historyDependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    historyDependency.imageMemoryBarrierCount = 1;
    historyDependency.pImageMemoryBarriers = &historyBarrier;
    vkCmdPipelineBarrier2(cmd, &historyDependency);
    if (temporalDepthHistoryEnabled(m_depthHistoryMode)) {
        // The graph enters this image as GENERAL for the compute write. Its
        // exit state, like color, is declared to the graph as sampled.
        VkImageMemoryBarrier2 depthBarrier{};
        depthBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        depthBarrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        depthBarrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
        depthBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        depthBarrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        depthBarrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        depthBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        depthBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        depthBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        depthBarrier.image = m_historyDepthTargets[historyKey(viewSlot, pending.writeIndex)].image;
        depthBarrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkDependencyInfo depthDependency{};
        depthDependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        depthDependency.imageMemoryBarrierCount = 1;
        depthDependency.pImageMemoryBarriers = &depthBarrier;
        vkCmdPipelineBarrier2(cmd, &depthDependency);
    }
    pending.historyWritten = true; // Factual recording only; settlement publishes it.
}

void TAAPass::execute(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot,
                      VkImageView hdrImageView, VkImageView velocityImageView,
                      VkImageView depthImageView) {
    prepareView(frameIndex, viewSlot, hdrImageView, velocityImageView, depthImageView);
    recordDispatch(cmd, frameIndex, viewSlot);
}

void TAAPass::execute(VkCommandBuffer cmd,
                      std::uint32_t frameIndex,
                      std::uint32_t viewSlot,
                      std::uint64_t renderSequence,
                      std::uint64_t targetGeneration,
                      bool viewHistoryValid,
                      bool contentHistoryReusable,
                      VkImage hdrImage,
                      VkImageView hdrImageView,
                      VkImageView velocityImageView,
                      VkImageView depthImageView) {
    // The old single-call interface cannot declare history resources and exit
    // states to RenderGraph. Keep it as an explicitly cold compatibility path.
    (void)renderSequence; (void)targetGeneration; (void)viewHistoryValid;
    (void)contentHistoryReusable; (void)hdrImage;
    execute(cmd, frameIndex, viewSlot, hdrImageView, velocityImageView, depthImageView);
}

void TAAPass::resize(const SceneTargetShape& targetShape) {
    recreateTargetsIfNeeded(targetShape, m_framesInFlight);
}

void TAAPass::recreateTargetsIfNeeded(const SceneTargetShape& targetShape, std::uint32_t framesInFlight) {
    if (prepareTargetsIfNeeded(targetShape, framesInFlight)) {
        commitPreparedTargets();
    }
}

void TAAPass::recordWithVelocity(VkCommandBuffer cmd, std::uint32_t frameIndex, std::uint32_t viewSlot,
                                 VkImageView hdrView, VkImageView velocityView, VkImageView depthView) {
    prepareView(frameIndex, viewSlot, hdrView, velocityView, depthView);
    recordDispatch(cmd, frameIndex, viewSlot);
}

void TAAPass::updateDescriptorsWithVelocity(std::uint32_t frameIndex, std::uint32_t viewSlot,
                                           VkImageView hdrView, VkImageView velocityView, VkImageView depthView) {
    prepareView(frameIndex, viewSlot, hdrView, velocityView, depthView);
}

void TAAPass::stageBypass(
        std::uint32_t frameIndex, std::uint32_t viewSlot,
        std::uint64_t renderSequence, std::uint64_t targetGeneration) {
    if (m_temporalUncertain || m_preparedTargets || frameIndex >= m_framesInFlight ||
        viewSlot >= m_targetShape.viewCount || renderSequence == 0 || targetGeneration == 0) {
        throw std::invalid_argument("TAAPass bypass has invalid temporal identity");
    }
    const std::size_t index = key(frameIndex, viewSlot);
    if (index >= m_pendingHistory.size() || m_pendingHistory[index].valid) {
        throw std::logic_error("TAAPass frame slot already has temporal work");
    }
    m_pendingHistory[index] = {
        .renderSequence = renderSequence,
        .targetGeneration = targetGeneration,
        .valid = true,
        .bypass = true,
    };
    m_legacyPrepared[index] = false;
}

bool TAAPass::isBypassed(std::uint32_t frameIndex, std::uint32_t viewSlot) const noexcept {
    if (frameIndex >= m_framesInFlight || viewSlot >= PresentationResourceKey::kMaxViews)
        return false;
    const auto index = key(frameIndex, viewSlot);
    return index < m_pendingHistory.size() && m_pendingHistory[index].valid &&
           m_pendingHistory[index].bypass;
}

void TAAPass::settleTemporalFrame(
        std::uint32_t frameIndex, bool accepted, bool submissionAttempted) noexcept {
    if (frameIndex >= m_framesInFlight || m_pendingHistory.empty() || m_temporalUncertain) return;
    if (!accepted && submissionAttempted) {
        for (std::uint32_t viewSlot = 0; viewSlot < PresentationResourceKey::kMaxViews; ++viewSlot) {
            if (m_pendingHistory[key(frameIndex, viewSlot)].valid) {
                // Physical and semantic outcome are unknown. FrameLoop stops;
                // retain this generation and candidate until checked teardown.
                m_temporalUncertain = true;
                return;
            }
        }
    }
    for (std::uint32_t viewSlot = 0; viewSlot < PresentationResourceKey::kMaxViews; ++viewSlot) {
        PendingHistoryFrame& pending = m_pendingHistory[key(frameIndex, viewSlot)];
        if (accepted && pending.valid && (pending.bypass || pending.historyWritten)) {
            AcceptedHistoryState& state = m_acceptedHistory[viewSlot];
            state.renderSequence = pending.renderSequence;
            state.targetGeneration = pending.targetGeneration;
            state.reusable = pending.historyWritten && pending.reusable;
            state.valid = pending.historyWritten;
            if (pending.historyWritten) m_historyInitialized[viewSlot][pending.writeIndex] = true;
        }
        pending = {};
        m_legacyPrepared[key(frameIndex, viewSlot)] = false;
    }
}

void TAAPass::prepare() {}

void TAAPass::cleanup() {
    destroy();
}

void TAAPass::execute(const vk::FrameContext& fc) {
    (void)fc;
}

void TAAPass::validate(std::vector<std::string>& /*failures*/) const {}

} // namespace mgfx
