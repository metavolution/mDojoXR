#include "HDRPass.h"
#include "TemporalDepthFormats.h"
#include "mgfx/vk/Common.h"
#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>

namespace mgfx {

namespace {
void validateHdrConfig(const HDRPassConfig& cfg) {
    if (!validTemporalDepthHistoryMode(cfg.temporalDepthHistoryMode) ||
        (temporalDepthHistoryEnabled(cfg.temporalDepthHistoryMode) &&
         (!temporalDepthHistoryBuilt() || !cfg.velocityBufferRequired || !cfg.normalGBufferRequired ||
          cfg.samples != VK_SAMPLE_COUNT_1_BIT)) ||
        (cfg.temporalWindPilot && !temporalDepthHistoryEnabled(cfg.temporalDepthHistoryMode)))
        throw std::invalid_argument("HDRPass requires a single-sample depth-qualified temporal observation recipe");
    if (cfg.viewCapacity == 0 || cfg.viewCapacity > PresentationResourceKey::kMaxViews ||
        cfg.opaqueViewCount == 0 || cfg.opaqueViewCount > cfg.viewCapacity) {
        throw std::invalid_argument("HDRPass requires valid view and opaque-view capacities");
    }
    if (cfg.framesInFlight == 0 ||
        cfg.hdrFormat == VK_FORMAT_UNDEFINED ||
        cfg.depthFormat == VK_FORMAT_UNDEFINED ||
        static_cast<std::size_t>(cfg.framesInFlight) >
            std::numeric_limits<std::size_t>::max() / PresentationResourceKey::kMaxViews) {
        throw std::invalid_argument("HDRPass requires valid formats and frame-slot capacity");
    }
    if (cfg.velocityBufferRequired && !cfg.normalGBufferRequired) {
        throw std::invalid_argument("HDRPass velocity attachment requires a normal G-buffer");
    }
    if (cfg.samples != VK_SAMPLE_COUNT_1_BIT && cfg.samples != VK_SAMPLE_COUNT_4_BIT) {
        throw std::invalid_argument("HDRPass supports only one or four samples");
    }
    if (cfg.samples == VK_SAMPLE_COUNT_4_BIT &&
        (cfg.normalGBufferRequired || cfg.velocityBufferRequired ||
         cfg.temporalWindPilot)) {
        throw std::invalid_argument("HDRPass four-sample pilot does not support auxiliary targets");
    }
    if (cfg.samples == VK_SAMPLE_COUNT_4_BIT &&
        (cfg.hzbDepthRequired || cfg.refractionEnabled || cfg.singleSampleTranslucency) &&
        cfg.depthFormat != VK_FORMAT_D32_SFLOAT) {
        throw std::invalid_argument("HDRPass four-sample HZB/refraction/mixed translucency requires D32_SFLOAT depth");
    }
}

bool supportsTemporalObservation(const vk::Device& device, VkFormat format, VkExtent2D extent) {
    if (device.physical() == VK_NULL_HANDLE) return false;
    const auto& limits = device.properties().limits;
    if (!extent.width || !extent.height || extent.width > limits.maxFramebufferWidth ||
        extent.height > limits.maxFramebufferHeight || extent.width > limits.maxImageDimension2D ||
        extent.height > limits.maxImageDimension2D ||
        !(limits.framebufferColorSampleCounts & VK_SAMPLE_COUNT_1_BIT)) return false;
    VkFormatProperties features{};
    vkGetPhysicalDeviceFormatProperties(device.physical(), format, &features);
    constexpr VkFormatFeatureFlags required = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                                               VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if ((features.optimalTilingFeatures & required) != required) return false;
    VkImageFormatProperties image{};
    constexpr VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    return vkGetPhysicalDeviceImageFormatProperties(device.physical(), format, VK_IMAGE_TYPE_2D,
        VK_IMAGE_TILING_OPTIMAL, usage, 0, &image) == VK_SUCCESS &&
        extent.width <= image.maxExtent.width && extent.height <= image.maxExtent.height &&
        image.maxExtent.depth >= 1 && image.maxMipLevels >= 1 && image.maxArrayLayers >= 1 &&
        image.maxResourceSize > 0 && (image.sampleCounts & VK_SAMPLE_COUNT_1_BIT);
}

void validateUniformHdrShape(const SceneTargetShape& shape, const HDRPassConfig& cfg) {
    if (!shape.valid() || shape.viewCount != cfg.viewCapacity) {
        throw std::invalid_argument("HDRPass requires a uniform target shape matching its view capacity");
    }
    const VkExtent2D first = shape.extent(0);
    for (std::uint32_t view = 1; view < shape.viewCount; ++view) {
        const VkExtent2D extent = shape.extent(view);
        if (extent.width != first.width || extent.height != first.height) {
            throw std::invalid_argument("HDRPass requires a uniform target shape matching its view capacity");
        }
    }
}
} // namespace

HDRPass::HDRPass(vk::Context* ctx, const HDRPassConfig& cfg)
    : m_ctx(ctx), m_cfg(cfg), m_opaqueLiveBytes(m_localOpaqueLiveBytes), m_opaquePeakBytes(m_localOpaquePeakBytes) {
    if (!m_ctx) throw std::invalid_argument("HDRPass requires a Vulkan context");
    validateHdrConfig(cfg);
}

HDRPass::HDRPass(vk::Context* ctx, const HDRPassConfig& cfg,
                 std::uint64_t& opaqueLiveBytes, std::uint64_t& opaquePeakBytes)
    : m_ctx(ctx), m_cfg(cfg), m_opaqueLiveBytes(opaqueLiveBytes), m_opaquePeakBytes(opaquePeakBytes) {
    if (!m_ctx) throw std::invalid_argument("HDRPass requires a Vulkan context");
    validateHdrConfig(cfg);
}

HDRPass::~HDRPass() {
    destroy();
}

void HDRPass::initialize(VkExtent2D currentExtent) {
    auto dev = m_ctx->device().logical();
    if (m_hdrSampler || m_depthSampler || m_normalSampler || m_opaqueSceneSampler)
        throw std::logic_error("HDRPass: already initialized");

    // Publish samplers only after all creation and target preparation succeed.
    // A failed attempt releases its private handles without touching live targets.
    VkSampler hdr = VK_NULL_HANDLE;
    VkSampler depth = VK_NULL_HANDLE;
    VkSampler normal = VK_NULL_HANDLE;
    VkSampler opaque = VK_NULL_HANDLE;
    const auto createSampler = [&](VkSampler& sampler, VkFilter filter, VkBorderColor border,
                                   float maxLod = 1.0f) {
        VkSamplerCreateInfo sci{};
        sci.sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter    = filter;
        sci.minFilter    = filter;
        sci.mipmapMode   = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.maxLod       = maxLod;
        sci.borderColor  = border;
        VkSampler created = VK_NULL_HANDLE;
        VK_CHECK(vkCreateSampler(dev, &sci, nullptr, &created));
        sampler = created;
    };
    try {
        createSampler(hdr, VK_FILTER_LINEAR, VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK);
        createSampler(depth, VK_FILTER_NEAREST, VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE);
        createSampler(normal, VK_FILTER_LINEAR, VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK);
        createSampler(opaque, VK_FILTER_LINEAR, VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK,
                      static_cast<float>(kOpaqueSceneMaxMips - 1U));
        recreateTargetsIfNeeded(currentExtent, m_cfg);
    } catch (...) {
        if (opaque) vkDestroySampler(dev, opaque, nullptr);
        if (normal) vkDestroySampler(dev, normal, nullptr);
        if (depth) vkDestroySampler(dev, depth, nullptr);
        if (hdr) vkDestroySampler(dev, hdr, nullptr);
        throw;
    }
    m_hdrSampler = hdr;
    m_depthSampler = depth;
    m_normalSampler = normal;
    m_opaqueSceneSampler = opaque;
}

void HDRPass::initialize(const SceneTargetShape& targetShape) {
    validateUniformHdrShape(targetShape, m_cfg);
    initialize(targetShape.extent(0));
}

void HDRPass::resize(const SceneTargetShape& targetShape) {
    recreateTargetsIfNeeded(targetShape, m_cfg);
}

void HDRPass::prepare() {}

void HDRPass::cleanup() {
    destroy();
}

void HDRPass::execute(const vk::FrameContext& fc) {
    (void)fc;
}

void HDRPass::validate(std::vector<std::string>& /*failures*/) const {}

void HDRPass::destroyTarget(Target& target) noexcept {
    if (!m_ctx) return;
    auto dev = m_ctx->device().logical();
    if (target.view)   { vkDestroyImageView(dev, target.view, nullptr); target.view = VK_NULL_HANDLE; }
    if (target.image)  { vkDestroyImage(dev, target.image, nullptr); target.image = VK_NULL_HANDLE; }
    if (target.memory) {
        if (target.opaqueAllocationBytes > 0 && m_opaqueLiveBytes >= target.opaqueAllocationBytes) {
            m_opaqueLiveBytes -= target.opaqueAllocationBytes;
        }
        m_ctx->freeMemory(target.memory);
        target.memory = VK_NULL_HANDLE;
    }
    target.opaqueAllocationBytes = 0;
    target.layout = VK_IMAGE_LAYOUT_UNDEFINED;
}

void HDRPass::releaseTarget(Target& target) noexcept {
    destroyTarget(target);
}

void HDRPass::destroyGeneration(TargetGeneration& generation) noexcept {
    for (auto& target : generation.hdrTargets) destroyTarget(target);
    for (auto& target : generation.colorRasterTargets) destroyTarget(target);
    for (auto& target : generation.depthTargets) destroyTarget(target);
    for (auto& target : generation.hzbDepthTargets) destroyTarget(target);
    for (auto& target : generation.translucentDepthTargets) destroyTarget(target);
    for (auto& target : generation.opaqueDepthTargets) destroyTarget(target);
    for (auto& target : generation.normalTargets) destroyTarget(target);
    for (auto& target : generation.velocityTargets) destroyTarget(target);
    for (auto& target : generation.expectedPreviousDepthTargets) destroyTarget(target);
    for (auto& target : generation.opaqueSceneTargets) destroyTarget(target);
}

void HDRPass::discardPreparedTargets() noexcept {
    if (!m_preparedTargets) return;
    destroyGeneration(*m_preparedTargets);
    m_preparedTargets.reset();
}

void HDRPass::destroy() {
    if (!m_ctx) return;
    discardPreparedTargets();

    for (auto& target : m_hdrTargets) destroyTarget(target);
    for (auto& target : m_colorRasterTargets) destroyTarget(target);
    for (auto& target : m_depthTargets) destroyTarget(target);
    for (auto& target : m_hzbDepthTargets) destroyTarget(target);
    for (auto& target : m_translucentDepthTargets) destroyTarget(target);
    for (auto& target : m_opaqueDepthTargets) destroyTarget(target);
    for (auto& target : m_normalTargets) destroyTarget(target);
    for (auto& target : m_velocityTargets) destroyTarget(target);
    for (auto& target : m_expectedPreviousDepthTargets) destroyTarget(target);
    for (auto& target : m_opaqueSceneTargets) destroyTarget(target);
    m_hdrTargets.clear();
    m_colorRasterTargets.clear();
    m_depthTargets.clear();
    m_hzbDepthTargets.clear();
    m_translucentDepthTargets.clear();
    m_opaqueDepthTargets.clear();
    m_normalTargets.clear();
    m_velocityTargets.clear();
    m_expectedPreviousDepthTargets.clear();
    m_opaqueSceneTargets.clear();
    m_extent = {0, 0};
    m_targetShape = {};

    auto dev = m_ctx->device().logical();
    if (m_hdrSampler) { vkDestroySampler(dev, m_hdrSampler, nullptr); m_hdrSampler = VK_NULL_HANDLE; }
    if (m_depthSampler) { vkDestroySampler(dev, m_depthSampler, nullptr); m_depthSampler = VK_NULL_HANDLE; }
    if (m_normalSampler) { vkDestroySampler(dev, m_normalSampler, nullptr); m_normalSampler = VK_NULL_HANDLE; }
    if (m_opaqueSceneSampler) { vkDestroySampler(dev, m_opaqueSceneSampler, nullptr); m_opaqueSceneSampler = VK_NULL_HANDLE; }
}

bool HDRPass::prepareTargetsIfNeeded(VkExtent2D currentExtent, const HDRPassConfig& cfg) {
    // A suspended surface retains the established no-op behavior. For a
    // drawable surface, reject invalid ownership facts before discarding any
    // already prepared candidate or allocating a replacement.
    validateHdrConfig(cfg);
    if (currentExtent.width == 0 || currentExtent.height == 0) {
        discardPreparedTargets();
        return false;
    }
    discardPreparedTargets();

    const std::size_t targetCount =
        static_cast<std::size_t>(cfg.framesInFlight) * PresentationResourceKey::kMaxViews;
    SceneTargetShape storageShape{};
    storageShape.viewCount = cfg.viewCapacity;
    for (std::uint32_t view = 0; view < cfg.viewCapacity; ++view) {
        storageShape.viewExtents[view] = currentExtent;
    }
    // Fixed descriptor slots retain independent images even when dormant.
    std::array<VkExtent2D, PresentationResourceKey::kMaxViews> slotExtents{};
    for (std::uint32_t view = 0; view < PresentationResourceKey::kMaxViews; ++view) {
        slotExtents[view] = storageShape.storageExtent(view);
    }
    const auto storageExtent = [&slotExtents](std::size_t index) {
        return slotExtents[index % PresentationResourceKey::kMaxViews];
    };
    const bool sameConfig =
        cfg.hdrFormat == m_cfg.hdrFormat &&
        cfg.depthFormat == m_cfg.depthFormat &&
        cfg.framesInFlight == m_cfg.framesInFlight &&
        cfg.refractionEnabled == m_cfg.refractionEnabled &&
        cfg.opaqueSceneCaptureMode == m_cfg.opaqueSceneCaptureMode &&
        cfg.normalGBufferRequired == m_cfg.normalGBufferRequired &&
        cfg.velocityBufferRequired == m_cfg.velocityBufferRequired &&
        cfg.temporalDepthHistoryMode == m_cfg.temporalDepthHistoryMode &&
        cfg.temporalWindPilot == m_cfg.temporalWindPilot &&
        cfg.hzbDepthRequired == m_cfg.hzbDepthRequired &&
        cfg.samples == m_cfg.samples &&
        cfg.opaqueViewCount == m_cfg.opaqueViewCount &&
        cfg.singleSampleTranslucency == m_cfg.singleSampleTranslucency &&
        cfg.viewCapacity == m_cfg.viewCapacity;
    const bool sameExtent =
        currentExtent.width == m_extent.width && currentExtent.height == m_extent.height;

    auto allReady = [&storageExtent](const std::vector<Target>& targets) {
        if (targets.empty()) return false;
        for (std::size_t i = 0; i < targets.size(); ++i) {
            const auto& target = targets[i];
            const VkExtent2D expected = storageExtent(i);
            if (target.image == VK_NULL_HANDLE || target.view == VK_NULL_HANDLE ||
                target.memory == VK_NULL_HANDLE || target.extent.width != expected.width ||
                target.extent.height != expected.height) return false;
        }
        return true;
    };
    auto allAbsent = [](const std::vector<Target>& targets) {
        for (const auto& target : targets) {
            if (target.image != VK_NULL_HANDLE || target.view != VK_NULL_HANDLE ||
                target.memory != VK_NULL_HANDLE) return false;
        }
        return true;
    };

    const auto captureLayout = resolveOpaqueSceneCaptureLayout(
        cfg.opaqueSceneCaptureMode, currentExtent.width, currentExtent.height);
    if (cfg.refractionEnabled && !captureLayout.valid())
        throw std::invalid_argument("HDRPass requires a valid opaque capture layout");
    const auto optionalReady = [&](const std::vector<Target>& targets, VkExtent2D extent,
                                   std::uint32_t mipLevels) {
        if (targets.size() != targetCount) return false;
        for (std::size_t i = 0; i < targets.size(); ++i) {
            const auto& target = targets[i];
            if (i % PresentationResourceKey::kMaxViews >= cfg.opaqueViewCount) {
                if (target.image || target.view || target.memory) return false;
            } else if (!target.image || !target.view || !target.memory ||
                       target.extent.width != extent.width || target.extent.height != extent.height ||
                       target.mipLevels != mipLevels) return false;
        }
        return true;
    };
    const bool liveGenerationReady =
        m_hdrTargets.size() == targetCount &&
        m_depthTargets.size() == targetCount &&
        m_normalTargets.size() == targetCount &&
        m_velocityTargets.size() == targetCount &&
        m_expectedPreviousDepthTargets.size() == targetCount &&
        m_opaqueSceneTargets.size() == targetCount &&
        allReady(m_hdrTargets) &&
        (cfg.samples == VK_SAMPLE_COUNT_1_BIT
            ? m_colorRasterTargets.empty()
            : m_colorRasterTargets.size() == targetCount && allReady(m_colorRasterTargets)) &&
        allReady(m_depthTargets) &&
        (cfg.samples == VK_SAMPLE_COUNT_4_BIT && cfg.hzbDepthRequired
            ? m_hzbDepthTargets.size() == targetCount && allReady(m_hzbDepthTargets)
            : m_hzbDepthTargets.empty()) &&
        (cfg.samples == VK_SAMPLE_COUNT_4_BIT && cfg.singleSampleTranslucency
            ? m_translucentDepthTargets.size() == targetCount && allReady(m_translucentDepthTargets) &&
              std::all_of(m_translucentDepthTargets.begin(), m_translucentDepthTargets.end(),
                          [](const auto& target) { return target.mipLevels == 1U; })
            : m_translucentDepthTargets.empty()) &&
        (cfg.samples == VK_SAMPLE_COUNT_4_BIT && cfg.refractionEnabled
            ? optionalReady(m_opaqueDepthTargets, currentExtent, 1U)
            : m_opaqueDepthTargets.empty()) &&
        (cfg.normalGBufferRequired ? allReady(m_normalTargets) : allAbsent(m_normalTargets)) &&
        (cfg.velocityBufferRequired ? allReady(m_velocityTargets) : allAbsent(m_velocityTargets)) &&
        (separateTemporalExpectedDepth(cfg.temporalDepthHistoryMode)
            ? allReady(m_expectedPreviousDepthTargets) : allAbsent(m_expectedPreviousDepthTargets)) &&
        (cfg.refractionEnabled ? optionalReady(m_opaqueSceneTargets,
                                              {captureLayout.width, captureLayout.height}, captureLayout.mipLevels)
                               : allAbsent(m_opaqueSceneTargets));

    if (sameExtent && sameConfig && liveGenerationReady) return false;

    if (temporalDepthHistoryEnabled(cfg.temporalDepthHistoryMode)) {
        const auto& device = m_ctx->device();
        const auto requiredAttachments = separateTemporalExpectedDepth(cfg.temporalDepthHistoryMode) ? 4u : 3u;
        if (device.properties().limits.maxColorAttachments < requiredAttachments ||
            !supportsTemporalObservation(device, temporalVelocityFormat(cfg.temporalDepthHistoryMode), currentExtent) ||
            (separateTemporalExpectedDepth(cfg.temporalDepthHistoryMode) &&
             !supportsTemporalObservation(device, VK_FORMAT_R32_SFLOAT, currentExtent)))
            throw std::runtime_error("HDRPass temporal observation format or image tuple unsupported");
    }

    VkDeviceSize maxCaptureBytes = 0;
    if (cfg.refractionEnabled && !m_ctx->device().supportsOpaqueSceneCapture(
            cfg.hdrFormat, currentExtent, {captureLayout.width, captureLayout.height},
            captureLayout.mipLevels,
            cfg.opaqueSceneCaptureMode == OpaqueSceneCaptureMode::HalfResolutionPyramid,
            &maxCaptureBytes)) {
        throw std::runtime_error("HDRPass opaque capture format or image tuple unsupported");
    }

    VkDeviceSize maxOpaqueDepthBytes = 0;
    if (cfg.samples == VK_SAMPLE_COUNT_4_BIT && cfg.refractionEnabled &&
        !m_ctx->device().supportsOpaqueDepthInterval(cfg.depthFormat, currentExtent,
                                                    &maxOpaqueDepthBytes)) {
        throw std::runtime_error("HDRPass four-sample refraction requires sampled D32 and RG32F storage/sampled depth interval");
    }
    VkDeviceSize maxTranslucentDepthBytes = 0;
    if (cfg.samples == VK_SAMPLE_COUNT_4_BIT && cfg.singleSampleTranslucency &&
        !m_ctx->device().supportsCompositeTranslucentDepth(cfg.depthFormat, currentExtent,
                                                          &maxTranslucentDepthBytes)) {
        throw std::runtime_error("HDRPass mixed translucency requires D32 4x-to-1x MIN depth resolve");
    }
    if (cfg.samples == VK_SAMPLE_COUNT_4_BIT) {
        const auto& device = m_ctx->device();
        const auto colorSamples = device.imageSampleCounts(
            cfg.hdrFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, currentExtent);
        const auto depthSamples = device.imageSampleCounts(
            cfg.depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, currentExtent);
        const auto resolvedColorSamples = device.imageSampleCounts(
            cfg.hdrFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT, currentExtent);
        if ((colorSamples & cfg.samples) == 0 || (depthSamples & cfg.samples) == 0 ||
            (resolvedColorSamples & VK_SAMPLE_COUNT_1_BIT) == 0) {
            throw std::runtime_error("HDRPass four-sample color/depth attachments are unsupported");
        }
        if (cfg.hzbDepthRequired &&
            (!device.supportsConservativeDepthResolve() ||
             (device.imageSampleCounts(cfg.depthFormat,
                  VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                  currentExtent) & VK_SAMPLE_COUNT_1_BIT) == 0)) {
            throw std::runtime_error("HDRPass four-sample HZB requires MAX depth resolve and a sampleable depth attachment");
        }
    }

    auto pending = std::make_unique<TargetGeneration>();
    pending->cfg = cfg;
    pending->extent = currentExtent;
    pending->hdrTargets.resize(targetCount);
    if (cfg.samples == VK_SAMPLE_COUNT_4_BIT) pending->colorRasterTargets.resize(targetCount);
    pending->depthTargets.resize(targetCount);
    if (cfg.samples == VK_SAMPLE_COUNT_4_BIT && cfg.hzbDepthRequired)
        pending->hzbDepthTargets.resize(targetCount);
    if (cfg.samples == VK_SAMPLE_COUNT_4_BIT && cfg.singleSampleTranslucency)
        pending->translucentDepthTargets.resize(targetCount);
    if (cfg.samples == VK_SAMPLE_COUNT_4_BIT && cfg.refractionEnabled)
        pending->opaqueDepthTargets.resize(targetCount);
    pending->normalTargets.resize(targetCount);
    pending->velocityTargets.resize(targetCount);
    pending->expectedPreviousDepthTargets.resize(targetCount);
    pending->opaqueSceneTargets.resize(targetCount);

    try {
        for (std::size_t i = 0; i < pending->hdrTargets.size(); ++i) {
            allocImage(pending->hdrTargets[i], storageExtent(i), cfg.hdrFormat,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        }
        for (std::size_t i = 0; i < pending->colorRasterTargets.size(); ++i) {
            allocImage(pending->colorRasterTargets[i], storageExtent(i), cfg.hdrFormat,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT, cfg.samples);
        }
        for (std::size_t i = 0; i < pending->depthTargets.size(); ++i) {
            allocImage(pending->depthTargets[i], storageExtent(i), cfg.depthFormat,
                       VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                           ((cfg.samples == VK_SAMPLE_COUNT_1_BIT || cfg.refractionEnabled)
                                ? VK_IMAGE_USAGE_SAMPLED_BIT : 0),
                       VK_IMAGE_ASPECT_DEPTH_BIT, cfg.samples);
        }
        for (std::size_t i = 0; i < pending->hzbDepthTargets.size(); ++i) {
            allocImage(pending->hzbDepthTargets[i], storageExtent(i), cfg.depthFormat,
                       VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                       VK_IMAGE_ASPECT_DEPTH_BIT, VK_SAMPLE_COUNT_1_BIT);
        }
        for (std::size_t i = 0; i < pending->translucentDepthTargets.size(); ++i) {
            allocImage(pending->translucentDepthTargets[i], cfg.depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                       storageExtent(i), VK_IMAGE_ASPECT_DEPTH_BIT, 1U, false,
                       VK_SAMPLE_COUNT_1_BIT, maxTranslucentDepthBytes);
        }
        for (std::size_t i = 0; i < pending->opaqueDepthTargets.size(); ++i) {
            if (i % PresentationResourceKey::kMaxViews >= cfg.opaqueViewCount) continue;
            allocImage(pending->opaqueDepthTargets[i], VK_FORMAT_R32G32_SFLOAT,
                       VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                       currentExtent, VK_IMAGE_ASPECT_COLOR_BIT, 1U, true,
                       VK_SAMPLE_COUNT_1_BIT, maxOpaqueDepthBytes);
        }
        if (cfg.normalGBufferRequired) {
            for (std::size_t i = 0; i < pending->normalTargets.size(); ++i) {
                allocImage(pending->normalTargets[i], storageExtent(i), cfg.hdrFormat,
                           VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
            }
        }
        if (cfg.velocityBufferRequired) {
            for (std::size_t i = 0; i < pending->velocityTargets.size(); ++i) {
                allocImage(pending->velocityTargets[i], storageExtent(i), temporalVelocityFormat(cfg.temporalDepthHistoryMode),
                           VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
            }
        }
        if (separateTemporalExpectedDepth(cfg.temporalDepthHistoryMode)) {
            for (std::size_t i = 0; i < pending->expectedPreviousDepthTargets.size(); ++i)
                allocImage(pending->expectedPreviousDepthTargets[i], storageExtent(i), VK_FORMAT_R32_SFLOAT,
                           VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        }
        if (cfg.refractionEnabled) {
            for (std::size_t i = 0; i < pending->opaqueSceneTargets.size(); ++i) {
                if (i % PresentationResourceKey::kMaxViews >= cfg.opaqueViewCount) continue;
                allocImage(pending->opaqueSceneTargets[i], cfg.hdrFormat,
                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                               VK_IMAGE_USAGE_SAMPLED_BIT,
                           {captureLayout.width, captureLayout.height}, VK_IMAGE_ASPECT_COLOR_BIT,
                           captureLayout.mipLevels, true, VK_SAMPLE_COUNT_1_BIT, maxCaptureBytes);
            }
        }
    } catch (...) {
        destroyGeneration(*pending);
        throw;
    }

    m_preparedTargets = std::move(pending);
    return true;
}

void HDRPass::commitPreparedTargets() noexcept {
    if (!m_preparedTargets) return;

    TargetGeneration& pending = *m_preparedTargets;
    const HDRPassConfig oldCfg = m_cfg;
    const VkExtent2D oldExtent = m_extent;
    m_cfg = pending.cfg;
    m_extent = pending.extent;
    // Publish only the committed full-size capacity; dormant slots are 1x1.
    m_targetShape = {};
    m_targetShape.viewCount = m_cfg.viewCapacity;
    for (std::uint32_t view = 0; view < m_cfg.viewCapacity; ++view)
        m_targetShape.viewExtents[view] = m_extent;
    pending.cfg = oldCfg;
    pending.extent = oldExtent;

    m_hdrTargets.swap(pending.hdrTargets);
    m_colorRasterTargets.swap(pending.colorRasterTargets);
    m_depthTargets.swap(pending.depthTargets);
    m_hzbDepthTargets.swap(pending.hzbDepthTargets);
    m_translucentDepthTargets.swap(pending.translucentDepthTargets);
    m_opaqueDepthTargets.swap(pending.opaqueDepthTargets);
    m_normalTargets.swap(pending.normalTargets);
    m_velocityTargets.swap(pending.velocityTargets);
    m_expectedPreviousDepthTargets.swap(pending.expectedPreviousDepthTargets);
    m_opaqueSceneTargets.swap(pending.opaqueSceneTargets);

    discardPreparedTargets();
}

bool HDRPass::recreateTargetsIfNeeded(VkExtent2D currentExtent, const HDRPassConfig& cfg) {
    const bool changed = prepareTargetsIfNeeded(currentExtent, cfg);
    if (changed) commitPreparedTargets();
    return changed;
}

bool HDRPass::recreateTargetsIfNeeded(const SceneTargetShape& targetShape, const HDRPassConfig& cfg) {
    validateUniformHdrShape(targetShape, cfg);
    return recreateTargetsIfNeeded(targetShape.extent(0), cfg);
}

void HDRPass::allocImage(Target& target, VkExtent2D extent, VkFormat fmt,
                         VkImageUsageFlags usage, VkImageAspectFlags aspect,
                         VkSampleCountFlagBits samples) {
    allocImage(target, fmt, usage, extent, aspect, 1U, false, samples);
}

void HDRPass::allocImage(Target& target, VkFormat fmt, VkImageUsageFlags usage,
                         VkExtent2D extent, VkImageAspectFlags aspect,
                         std::uint32_t mipLevels, bool accountOpaque,
                         VkSampleCountFlagBits samples, VkDeviceSize maxAllocationBytes) {
    if (samples != VK_SAMPLE_COUNT_1_BIT && mipLevels != 1U) {
        throw std::invalid_argument("HDRPass multisampled images require one mip level");
    }
    auto& dev = m_ctx->device();
    const bool allowTransient = (samples != VK_SAMPLE_COUNT_1_BIT);
    const VkExtent2D targetExtent = (extent.width != 0 && extent.height != 0) ? extent : m_extent;
    const VkImageUsageFlags negotiatedUsage =
        negotiateTransientAttachmentUsage(dev, fmt, usage, targetExtent, samples, 0, allowTransient);
    VkImageCreateInfo ici{};
    ici.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType     = VK_IMAGE_TYPE_2D;
    ici.format        = fmt;
    ici.extent        = { extent.width, extent.height, 1 };
    ici.mipLevels     = mipLevels;
    ici.arrayLayers   = 1;
    ici.samples       = samples;
    ici.tiling        = VK_IMAGE_TILING_OPTIMAL;
    ici.usage         = negotiatedUsage;
    ici.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VK_CHECK(vkCreateImage(dev.logical(), &ici, nullptr, &target.image));

    VkMemoryRequirements mr{};
    try {
        vkGetImageMemoryRequirements(dev.logical(), target.image, &mr);
        if (mr.size > maxAllocationBytes)
            throw std::runtime_error("HDRPass image memory requirements exceed format resource limit");

        VK_CHECK(allocateAttachmentMemoryWithLazyFallback(*m_ctx, mr, negotiatedUsage, &target.memory));
        VK_CHECK(vkBindImageMemory(dev.logical(), target.image, target.memory, 0));

        VkImageViewCreateInfo ivi{};
        ivi.sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivi.image    = target.image;
        ivi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivi.format   = fmt;
        ivi.subresourceRange = { aspect, 0, mipLevels, 0, 1 };
        VK_CHECK(vkCreateImageView(dev.logical(), &ivi, nullptr, &target.view));
    } catch (...) {
        destroyTarget(target);
        throw;
    }
    target.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    target.extent = extent;
    target.mipLevels = mipLevels;
    if (accountOpaque) {
        target.opaqueAllocationBytes = mr.size;
        m_opaqueLiveBytes += mr.size;
        if (m_opaqueLiveBytes > m_opaquePeakBytes) {
            m_opaquePeakBytes = m_opaqueLiveBytes;
        }
    }
}

bool HDRPass::ensureVelocityTarget(std::uint32_t frameIdx, std::uint32_t viewSlot) {
    if (!m_cfg.velocityBufferRequired || frameIdx >= m_cfg.framesInFlight ||
        viewSlot >= PresentationResourceKey::kMaxViews) return false;
    const std::size_t idx = key(frameIdx, viewSlot);
    if (idx < m_velocityTargets.size() && m_velocityTargets[idx].image != VK_NULL_HANDLE) {
        return true;
    }
    if (idx >= m_velocityTargets.size()) {
        m_velocityTargets.resize(static_cast<std::size_t>(m_cfg.framesInFlight) * PresentationResourceKey::kMaxViews);
    }
    const VkExtent2D ext = extent(viewSlot);
    if (ext.width == 0 || ext.height == 0) return false;
    allocImage(m_velocityTargets[idx], ext, temporalVelocityFormat(m_cfg.temporalDepthHistoryMode),
               VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
               VK_IMAGE_ASPECT_COLOR_BIT);
    return m_velocityTargets[idx].image != VK_NULL_HANDLE;
}

bool HDRPass::ensureOpaqueColorCopy() {
    return ensureOpaqueSceneTargets();
}

std::uint64_t HDRPass::opaqueSceneAllocationBytes() const noexcept {
    std::uint64_t total = 0;
    for (const auto& target : m_opaqueSceneTargets) {
        total += target.opaqueAllocationBytes;
    }
    for (const auto& target : m_opaqueDepthTargets) {
        total += target.opaqueAllocationBytes;
    }
    return total;
}

bool HDRPass::opaqueSceneTargetsAllocated() const noexcept {
    const auto layout = resolveOpaqueSceneCaptureLayout(
        m_cfg.opaqueSceneCaptureMode, m_extent.width, m_extent.height);
    const auto targetCount = static_cast<std::size_t>(m_cfg.framesInFlight) * PresentationResourceKey::kMaxViews;
    if (!layout.valid() || m_opaqueSceneTargets.size() != targetCount) return false;
    for (std::size_t i = 0; i < targetCount; ++i) {
        const auto& target = m_opaqueSceneTargets[i];
        if (!opaqueViewActive(static_cast<std::uint32_t>(i % PresentationResourceKey::kMaxViews))) {
            if (target.image || target.view || target.memory) return false;
        } else if (!target.image || !target.view || !target.memory ||
                   target.extent.width != layout.width || target.extent.height != layout.height ||
                   target.mipLevels != layout.mipLevels) return false;
    }
    return true;
}

bool HDRPass::ensureOpaqueSceneTargets() {
    if (!m_cfg.refractionEnabled) return false;
    const auto targetCount = static_cast<std::size_t>(m_cfg.framesInFlight) * PresentationResourceKey::kMaxViews;
    const auto incomplete = [](const auto& target) { return !target.image || !target.view; };
    if (!m_ctx || m_opaqueSceneTargets.size() != targetCount ||
        m_hdrTargets.size() != targetCount || m_depthTargets.size() != targetCount ||
        std::any_of(m_hdrTargets.begin(), m_hdrTargets.end(), incomplete) ||
        std::any_of(m_depthTargets.begin(), m_depthTargets.end(), incomplete)) {
        return false;
    }
    if (opaqueSceneTargetsAllocated()) return true;

    const auto capture = resolveOpaqueSceneCaptureLayout(m_cfg.opaqueSceneCaptureMode,
                                                          m_extent.width, m_extent.height);
    VkDeviceSize maxCaptureBytes = 0;
    if (!capture.valid() || !m_ctx->device().supportsOpaqueSceneCapture(
            m_cfg.hdrFormat, m_extent, {capture.width, capture.height}, capture.mipLevels,
            m_cfg.opaqueSceneCaptureMode == OpaqueSceneCaptureMode::HalfResolutionPyramid,
            &maxCaptureBytes)) return false;
    // Never replace a partial/live family in place. Prepare all missing images
    // privately and publish only once every target has succeeded.
    std::vector<Target> pending(targetCount);
    try {
        for (std::size_t i = 0; i < targetCount; ++i) {
            const auto& existing = m_opaqueSceneTargets[i];
            if (!opaqueViewActive(static_cast<std::uint32_t>(i % PresentationResourceKey::kMaxViews))) {
                if (existing.image || existing.view || existing.memory) {
                    for (auto& target : pending) destroyTarget(target);
                    return false;
                }
                continue;
            }
            if (existing.image || existing.view || existing.memory) {
                if (!existing.image || !existing.view || !existing.memory ||
                    existing.extent.width != capture.width || existing.extent.height != capture.height ||
                    existing.mipLevels != capture.mipLevels) {
                    for (auto& target : pending) destroyTarget(target);
                    return false;
                }
                continue;
            }
            allocImage(pending[i], m_cfg.hdrFormat,
                       VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                           VK_IMAGE_USAGE_SAMPLED_BIT,
                       {capture.width, capture.height}, VK_IMAGE_ASPECT_COLOR_BIT,
                       capture.mipLevels, true, VK_SAMPLE_COUNT_1_BIT, maxCaptureBytes);
        }
    } catch (...) {
        for (auto& target : pending) destroyTarget(target);
        throw;
    }
    for (std::size_t i = 0; i < targetCount; ++i) {
        if (pending[i].image) std::swap(m_opaqueSceneTargets[i], pending[i]);
    }
    return opaqueSceneTargetsAllocated();
}

bool HDRPass::refractionRuntimeResourcesAvailable() const {
    if (!m_cfg.refractionEnabled) return true;
    if (!opaqueSceneTargetsAllocated()) return false;
    if (m_cfg.samples == VK_SAMPLE_COUNT_1_BIT) return true;
    const auto targetCount = static_cast<std::size_t>(m_cfg.framesInFlight) * PresentationResourceKey::kMaxViews;
    if (m_opaqueDepthTargets.size() != targetCount) return false;
    for (std::size_t i = 0; i < targetCount; ++i) {
        const auto& target = m_opaqueDepthTargets[i];
        if (!opaqueViewActive(static_cast<std::uint32_t>(i % PresentationResourceKey::kMaxViews))) {
            if (target.image || target.view || target.memory) return false;
        } else if (!target.image || !target.view || !target.memory || target.mipLevels != 1 ||
                   target.extent.width != m_extent.width || target.extent.height != m_extent.height) return false;
    }
    return true;
}

} // namespace mgfx
