#include "DirectForwardTargets.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Common.h"

#include <limits>
#include <stdexcept>

namespace mgfx {
namespace {

bool sameConfig(const DirectForwardTargets::Config& a,
                const DirectForwardTargets::Config& b) noexcept {
    return a.extent.width == b.extent.width && a.extent.height == b.extent.height &&
           a.colorFormat == b.colorFormat && a.depthFormat == b.depthFormat &&
           a.samples == b.samples && a.preferTransient == b.preferTransient &&
           a.subsampled == b.subsampled && a.viewCapacity == b.viewCapacity &&
           a.arrayLayers == b.arrayLayers;
}

FrameImageTarget borrow(const vk::Image& image) noexcept {
    return {image.handle(), image.view()};
}

} // namespace

DirectForwardTargets::DirectForwardTargets(vk::Context& context, std::uint32_t framesInFlight)
    : m_context(context), m_framesInFlight(framesInFlight) {
    if (framesInFlight == 0 ||
        framesInFlight > std::numeric_limits<std::size_t>::max() / PresentationResourceKey::kMaxViews)
        throw std::invalid_argument("DirectForwardTargets: invalid frame-slot count");
}

bool DirectForwardTargets::prepareTargetsIfNeeded(const Config& config) {
    discardPreparedTargets();
    // Keep the direct contract narrow: display-linear shading into sRGB,
    // supported direct depth (D32, X8_D24, D24_S8, D16), and explicit 1/2/4/8
    // samples shared by every pipeline.
    if (config.extent.width == 0 || config.extent.height == 0 ||
        config.viewCapacity == 0 || config.viewCapacity > PresentationResourceKey::kMaxViews ||
        (config.arrayLayers != 1 && config.arrayLayers != 2) ||
        (config.arrayLayers == 2 && config.viewCapacity < 2) ||
        (config.colorFormat != VK_FORMAT_R8G8B8A8_SRGB &&
         config.colorFormat != VK_FORMAT_B8G8R8A8_SRGB) ||
        !isSupportedDirectDepthFormat(config.depthFormat) ||
        (config.samples != VK_SAMPLE_COUNT_1_BIT && config.samples != VK_SAMPLE_COUNT_2_BIT &&
         config.samples != VK_SAMPLE_COUNT_4_BIT && config.samples != VK_SAMPLE_COUNT_8_BIT))
        throw std::invalid_argument("DirectForwardTargets: unsupported attachment recipe");
    if (m_generations.hasLive() && sameConfig(m_generations.live()->config, config)) return false;

    const auto& device = m_context.device();
    if (config.arrayLayers == 2 && !device.supportsMultiview())
        throw std::runtime_error("DirectForwardTargets: multiview support unavailable");
    if (config.subsampled && !device.fragmentDensityDevicePlan().fragmentDensityMap)
        throw std::runtime_error("DirectForwardTargets: fragment density map support unavailable");
    if (config.subsampled && config.arrayLayers == 2 &&
        device.fragmentDensityMapCapabilities().maxSubsampledArrayLayers < 2)
        throw std::runtime_error("DirectForwardTargets: 2-layer subsampled multiview attachment support unavailable");
    const VkImageCreateFlags imageFlags =
        config.subsampled ? VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT : 0;
    const auto colorSupport = device.attachmentSampleCounts(
        config.colorFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, config.extent, imageFlags);
    const auto depthSupport = device.attachmentSampleCounts(
        config.depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, config.extent, imageFlags);
    const auto required = static_cast<VkSampleCountFlags>(config.samples) | VK_SAMPLE_COUNT_1_BIT;
    if ((colorSupport & required) != required || (depthSupport & required) != required)
        throw std::runtime_error("DirectForwardTargets: native color/depth sample support unavailable");

    const auto depthUsage = negotiateTransientAttachmentUsage(
        device, config.depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
        config.extent, config.samples, imageFlags, config.preferTransient);
    const auto colorUsage = config.samples == VK_SAMPLE_COUNT_1_BIT
        ? static_cast<VkImageUsageFlags>(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)
        : negotiateTransientAttachmentUsage(
            device, config.colorFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
            config.extent, config.samples, imageFlags, config.preferTransient);

    auto candidate = std::make_unique<Generation>();
    candidate->config = config;
    candidate->targets.resize(static_cast<std::size_t>(m_framesInFlight) * PresentationResourceKey::kMaxViews);
    const auto allocate = [&](VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect) {
        vk::Image::CreateInfo info{};
        info.width = config.extent.width;
        info.height = config.extent.height;
        info.arrayLayers = config.arrayLayers;
        info.force2DArrayView = (config.arrayLayers > 1);
        info.format = format;
        info.usage = usage;
        info.aspect = aspect;
        info.samples = config.samples;
        info.createSampler = false;
        info.preferLazyMemory = (usage & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT) != 0;
        info.subsampledAttachment = config.subsampled;
        std::unique_ptr<vk::Image> image;
        try {
            image = std::make_unique<vk::Image>(m_context, info);
        } catch (const vk::VulkanError& error) {
            // Transient image support does not guarantee a usable memory type
            // or a successful lazy allocation. Bound recovery to one ordinary
            // attachment attempt; never treat device loss as an optimization miss.
            if (!info.preferLazyMemory ||
                (error.result() != VK_ERROR_OUT_OF_DEVICE_MEMORY &&
                 error.result() != VK_ERROR_FEATURE_NOT_PRESENT &&
                 error.result() != VK_ERROR_FORMAT_NOT_SUPPORTED))
                throw;
            info.usage &= ~static_cast<VkImageUsageFlags>(VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT);
            info.preferLazyMemory = false;
            image = std::make_unique<vk::Image>(m_context, info);
        }
        auto& stats = candidate->allocation;
        if (image->allocationSize() > std::numeric_limits<VkDeviceSize>::max() - stats.bytes)
            throw std::overflow_error("DirectForwardTargets: allocation accounting overflow");
        stats.bytes += image->allocationSize();
        if ((image->memoryProperties() & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) != 0)
            stats.lazyBytes += image->allocationSize();
        ++stats.imageCount;
        if ((image->usage() & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT) != 0)
            ++stats.transientImageCount;
        return image;
    };
    // Keys retain the fixed frame-by-max-view stride; multiview stereo owns one
    // 2-layer attachment pair in viewSlot 0 covering both eyes.
    const std::uint32_t allocatedViewSlots = (config.arrayLayers > 1) ? 1u : config.viewCapacity;
    for (std::uint32_t frameSlot = 0; frameSlot < m_framesInFlight; ++frameSlot) {
        for (std::uint32_t viewSlot = 0; viewSlot < allocatedViewSlots; ++viewSlot) {
            auto& target = candidate->targets[PresentationResourceKey{frameSlot, viewSlot}.index(m_framesInFlight)];
            if (config.samples != VK_SAMPLE_COUNT_1_BIT)
                target.color = allocate(config.colorFormat, colorUsage, VK_IMAGE_ASPECT_COLOR_BIT);
            target.depth = allocate(config.depthFormat, depthUsage, VK_IMAGE_ASPECT_DEPTH_BIT);
        }
    }
    m_generations.stage(std::move(candidate));
    return true;
}

void DirectForwardTargets::discardPreparedTargets() noexcept {
    m_generations.discardPrepared();
}

void DirectForwardTargets::commitPreparedTargets() noexcept {
    if (!m_generations.hasPrepared()) return;
    m_generations.swapPreparedIntoLive();
    // Caller has retired all uses, including descriptors, of the replaced images.
}

FrameSceneTargets DirectForwardTargets::sceneTargets(
        PresentationResourceKey key, const FrameViewContext& acquiredView) const {
    if (!m_generations.hasLive()) throw std::logic_error("DirectForwardTargets: no committed generation");
    const auto* m_live = m_generations.live();
    const auto& config = m_live->config;
    const VkImageView outputImageView = (config.arrayLayers > 1)
        ? acquiredView.stereoArrayTargetImageView
        : acquiredView.targetImageView;
    if (acquiredView.viewCount == 0 || acquiredView.viewCount > PresentationResourceKey::kMaxViews ||
        acquiredView.viewCount > config.viewCapacity ||
        (config.arrayLayers > 1 && (acquiredView.viewCount != 2 || !acquiredView.useXR || key.viewSlot != 0)) ||
        acquiredView.eyeIndex >= acquiredView.viewCount ||
        key.viewSlot != acquiredView.resourceViewSlot ||
        acquiredView.targetImage == VK_NULL_HANDLE || outputImageView == VK_NULL_HANDLE ||
        (acquiredView.densityMap.image == VK_NULL_HANDLE) !=
            (acquiredView.densityMap.view == VK_NULL_HANDLE) ||
        acquiredView.densityMap.valid() != config.subsampled ||
        (config.subsampled && !acquiredView.useXR) ||
        acquiredView.offset.x != 0 || acquiredView.offset.y != 0 ||
        acquiredView.extent.width != config.extent.width || acquiredView.extent.height != config.extent.height ||
        (!acquiredView.useXR && acquiredView.viewCount != 1))
        throw std::invalid_argument("DirectForwardTargets: incompatible acquired output");
    const auto index = key.index(m_framesInFlight);
    if (key.viewSlot >= ((config.arrayLayers > 1) ? 1u : config.viewCapacity))
        throw std::invalid_argument("DirectForwardTargets: incompatible acquired output");
    const auto& target = m_live->targets.at(index);
    const FrameImageTarget output{acquiredView.targetImage, outputImageView};
    if (config.subsampled &&
        (acquiredView.densityMap.image == output.image ||
         acquiredView.densityMap.view == output.view ||
         acquiredView.densityMap.image == target.depth->handle() ||
         acquiredView.densityMap.view == target.depth->view() ||
         (target.color &&
          (acquiredView.densityMap.image == target.color->handle() ||
           acquiredView.densityMap.view == target.color->view())))) {
        throw std::invalid_argument("DirectForwardTargets: incompatible acquired output");
    }
    FrameSceneTargets result{};
    result.key = key;
    result.extent = config.extent;
    result.colorFormat = config.colorFormat;
    result.depthFormat = config.depthFormat;
    result.samples = config.samples;
    result.depth = borrow(*target.depth);
    result.translucentDepth = result.depth;
    result.translucentSamples = config.samples;
    result.densityMap = acquiredView.densityMap;
    if (config.samples == VK_SAMPLE_COUNT_1_BIT) {
        result.color = output; // STORE native output; no resolve or app color allocation
    } else {
        result.color = borrow(*target.color);
        result.colorResolve = output; // resolve before discarding the MSAA source
    }
    return result;
}

DirectForwardTargets::AllocationStats DirectForwardTargets::allocationStats() const noexcept {
    return m_generations.hasLive() ? m_generations.live()->allocation : AllocationStats{};
}

DirectForwardTargets::AllocationStats DirectForwardTargets::preparedAllocationStats() const noexcept {
    return m_generations.hasPrepared() ? m_generations.prepared()->allocation : AllocationStats{};
}

bool DirectForwardTargets::matchesConfig(const Config& config) const noexcept {
    return m_generations.hasLive() && sameConfig(m_generations.live()->config, config);
}

} // namespace mgfx
