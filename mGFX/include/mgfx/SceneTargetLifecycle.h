#pragma once

#include "mgfx/PresentationExtentPolicy.h"
#include "mgfx/PresentationResourceRefresh.h"
#include "mgfx/RenderTargetRebuildPolicy.h"
#include "mgfx/SceneTargetShape.h"

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vulkan/vulkan.h>

namespace mgfx {

// Value-only authority for scene-target intent/publication identity.
//
// Vulkan objects do not live here. Engine/ScenePass/PostProcessPipeline own the
// actual resources; this class keeps the facts that must change together:
// requested pixel budget, published shape/generation, accepted presentation
// surface, retry suppression, and the last queue submission using the active
// generation. This makes resource owners consumers of one lifecycle state
// instead of six loosely-related Engine members.
class SceneTargetLifecycle final {
public:
    void initialize(float requestedScale,
                    const SceneTargetShape& shape,
                    std::uint64_t generation,
                    PresentationSurfaceState acceptedSurface) {
        if (!requestRenderScale(requestedScale) || !shape.valid() || generation == 0U) {
            throw std::invalid_argument("SceneTargetLifecycle initialization is invalid");
        }
        shape_ = shape;
        effectiveScale_ = requestedScale_;
        generation_ = generation;
        acceptedSurface_ = acceptedSurface;
        lastSubmittedSerial_ = 0U;
        rebuildState_.clear();
    }

    [[nodiscard]] bool requestRenderScale(float scale) noexcept {
        if (!validSceneRenderScale(scale)) {
            return false;
        }
        requestedScale_ = scale;
        return true;
    }

    [[nodiscard]] float requestedRenderScale() const noexcept {
        return requestedScale_;
    }
    [[nodiscard]] float effectiveRenderScale() const noexcept {
        return effectiveScale_;
    }
    [[nodiscard]] bool scaleRequestPending() const noexcept {
        return requestedScale_ != effectiveScale_;
    }
    [[nodiscard]] const SceneTargetShape& shape() const noexcept { return shape_; }
    [[nodiscard]] std::uint64_t generation() const noexcept { return generation_; }
    [[nodiscard]] std::uint64_t lastSubmittedSerial() const noexcept {
        return lastSubmittedSerial_;
    }
    [[nodiscard]] const PresentationSurfaceState& acceptedSurface() const noexcept {
        return acceptedSurface_;
    }
    [[nodiscard]] bool requestBlocked() const noexcept { return rebuildState_.blocked; }

    [[nodiscard]] std::optional<std::uint64_t> nextGeneration() const noexcept {
        if (generation_ == std::numeric_limits<std::uint64_t>::max()) {
            return std::nullopt;
        }
        return generation_ + 1U;
    }

    // Publication is a no-fail state transition performed only after every
    // resource candidate has been prepared. Candidate attempts never consume
    // a generation ID.
    void publish(const SceneTargetShape& shape, std::uint64_t generation) noexcept {
        shape_ = shape;
        effectiveScale_ = requestedScale_;
        generation_ = generation;
        lastSubmittedSerial_ = 0U;
    }

    // If a new scale request rounds to the already-published pixel shape, no
    // GPU resource generation is required. Accept the semantic scale only
    // after frame admission confirms that existing resources are valid.
    void acceptRequestedScale() noexcept { effectiveScale_ = requestedScale_; }

    void noteSubmitted(std::uint64_t generation,
                       std::uint64_t submissionSerial) noexcept {
        if (generation == generation_ && submissionSerial != 0U) {
            lastSubmittedSerial_ = submissionSerial;
        }
    }

    void acceptSurface(PresentationSurfaceState surface) noexcept {
        acceptedSurface_ = surface;
    }

    [[nodiscard]] bool blocksRequest(PresentationSurfaceState surface,
                                     const SceneTargetShape& requestedShape) const noexcept {
        return rebuildState_.blocks(
            surface.swapchainGeneration, surface.extent, requestedShape);
    }

    void blockRequest(PresentationSurfaceState surface,
                      const SceneTargetShape& requestedShape) noexcept {
        rebuildState_.block(
            surface.swapchainGeneration, surface.extent, requestedShape);
    }

    void clearBlockedRequest() noexcept { rebuildState_.clear(); }

private:
    float requestedScale_ = 1.0f;
    float effectiveScale_ = 1.0f;
    SceneTargetShape shape_{};
    std::uint64_t generation_ = 0U;
    std::uint64_t lastSubmittedSerial_ = 0U;
    PresentationSurfaceState acceptedSurface_{};
    RenderTargetRebuildState rebuildState_{};
};

// Universal move-only target generation slot managing live and prepared generations.
// Supports safe multi-owner transaction preflight: candidates are prepared out-of-place,
// staged into m_prepared, and committed to m_live only after all fallible steps succeed.
template <typename T>
class TargetGenerationSlot {
public:
    TargetGenerationSlot() = default;
    ~TargetGenerationSlot() = default;

    TargetGenerationSlot(const TargetGenerationSlot&) = delete;
    TargetGenerationSlot& operator=(const TargetGenerationSlot&) = delete;

    TargetGenerationSlot(TargetGenerationSlot&&) noexcept = default;
    TargetGenerationSlot& operator=(TargetGenerationSlot&&) noexcept = default;

    [[nodiscard]] T* live() noexcept { return m_live.get(); }
    [[nodiscard]] const T* live() const noexcept { return m_live.get(); }
    [[nodiscard]] T* prepared() noexcept { return m_prepared.get(); }
    [[nodiscard]] const T* prepared() const noexcept { return m_prepared.get(); }
    [[nodiscard]] bool hasLive() const noexcept { return static_cast<bool>(m_live); }
    [[nodiscard]] bool hasPrepared() const noexcept { return static_cast<bool>(m_prepared); }

    void stage(std::unique_ptr<T> candidate) noexcept { m_prepared = std::move(candidate); }
    std::unique_ptr<T> takePrepared() noexcept { return std::move(m_prepared); }
    std::unique_ptr<T> takeLive() noexcept { return std::move(m_live); }
    void setLive(std::unique_ptr<T> next) noexcept { m_live = std::move(next); }

    template <typename DestroyFn>
    void discardPrepared(DestroyFn&& destroy) noexcept {
        if (m_prepared) {
            destroy(*m_prepared);
            m_prepared.reset();
        }
    }

    void discardPrepared() noexcept {
        m_prepared.reset();
    }

    std::unique_ptr<T> swapPreparedIntoLive() noexcept {
        if (!m_prepared) return nullptr;
        std::unique_ptr<T> oldLive = std::move(m_live);
        m_live = std::move(m_prepared);
        return oldLive;
    }

    template <typename DestroyFn>
    std::unique_ptr<T> replaceLiveWithPrepared(DestroyFn&& destroyOld) {
        std::unique_ptr<T> oldLive = swapPreparedIntoLive();
        if (oldLive) {
            destroyOld(*oldLive);
        }
        return oldLive;
    }

    template <typename DestroyFn>
    void reset(DestroyFn&& destroy) noexcept {
        if (m_prepared) {
            destroy(*m_prepared);
            m_prepared.reset();
        }
        if (m_live) {
            destroy(*m_live);
            m_live.reset();
        }
    }

    void reset() noexcept {
        m_prepared.reset();
        m_live.reset();
    }

private:
    std::unique_ptr<T> m_live;
    std::unique_ptr<T> m_prepared;
};

namespace vk {

// Shared AttachmentMemoryPolicy helpers for negotiating transient attachment usage
// and allocating lazily backed attachment memory with ordinary device-local fallback.

template <typename DeviceT>
[[nodiscard]] inline VkImageUsageFlags negotiateTransientAttachmentUsage(
    const DeviceT& device,
    VkFormat format,
    VkImageUsageFlags baseUsage,
    VkExtent2D extent,
    VkSampleCountFlagBits samples,
    VkImageCreateFlags flags = 0,
    bool allowTransient = true) noexcept {
    constexpr VkImageUsageFlags kAllowedAttachmentBits =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;

    if (!allowTransient || (baseUsage & ~kAllowedAttachmentBits) != 0 ||
        format == VK_FORMAT_UNDEFINED || extent.width == 0 || extent.height == 0) {
        return baseUsage;
    }

    if constexpr (requires { device.physical(); }) {
        const VkPhysicalDevice physical = device.physical();
        if (physical != VK_NULL_HANDLE) {
            const VkImageUsageFlags candidateUsage =
                baseUsage | static_cast<VkImageUsageFlags>(VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT);
            VkImageFormatProperties imageProps{};
            if (vkGetPhysicalDeviceImageFormatProperties(
                    physical,
                    format,
                    VK_IMAGE_TYPE_2D,
                    VK_IMAGE_TILING_OPTIMAL,
                    candidateUsage,
                    flags,
                    &imageProps) == VK_SUCCESS) {
                if (imageProps.maxExtent.width >= extent.width &&
                    imageProps.maxExtent.height >= extent.height &&
                    (imageProps.sampleCounts & samples) != 0) {
                    return candidateUsage;
                }
            }
            return baseUsage;
        }
    }

    if constexpr (requires { device.attachmentSampleCounts(format, baseUsage, extent, flags); }) {
        const VkImageUsageFlags candidateUsage =
            baseUsage | static_cast<VkImageUsageFlags>(VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT);
        if ((device.attachmentSampleCounts(format, candidateUsage, extent, flags) & samples) != 0) {
            return candidateUsage;
        }
    }

    return baseUsage;
}

[[nodiscard]] inline std::optional<std::uint32_t> tryFindAttachmentMemoryTypeIndex(
    const VkPhysicalDeviceMemoryProperties& memoryProps,
    std::uint32_t memoryTypeBits,
    bool preferLazy) noexcept {
    if (preferLazy) {
        constexpr VkMemoryPropertyFlags lazyFlags =
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT;
        for (std::uint32_t i = 0; i < memoryProps.memoryTypeCount; ++i) {
            const auto flags = memoryProps.memoryTypes[i].propertyFlags;
            if ((memoryTypeBits & (1u << i)) != 0 &&
                (flags & lazyFlags) == lazyFlags) {
                return i;
            }
        }
    }
    for (std::uint32_t i = 0; i < memoryProps.memoryTypeCount; ++i) {
        const auto flags = memoryProps.memoryTypes[i].propertyFlags;
        if ((memoryTypeBits & (1u << i)) != 0 &&
            (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0 &&
            (flags & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) == 0) {
            return i;
        }
    }
    return std::nullopt;
}

[[nodiscard]] inline std::uint32_t findAttachmentMemoryTypeIndex(
    const VkPhysicalDeviceMemoryProperties& memoryProps,
    std::uint32_t memoryTypeBits,
    bool preferLazy) {
    if (const auto index = tryFindAttachmentMemoryTypeIndex(memoryProps, memoryTypeBits, preferLazy))
        return *index;
    throw std::runtime_error("AttachmentMemoryPolicy: no suitable device-local attachment memory type");
}

template <typename ContextT>
inline VkResult allocateAttachmentMemoryWithLazyFallback(
    ContextT& ctx,
    const VkMemoryRequirements& memReq,
    VkImageUsageFlags usage,
    VkDeviceMemory* outMemory) {
    if (!outMemory) return VK_ERROR_INITIALIZATION_FAILED;

    VkPhysicalDeviceMemoryProperties memProps{};
    if constexpr (requires { ctx.device().memoryProps(); }) {
        memProps = ctx.device().memoryProps();
    }
    if (memProps.memoryTypeCount == 0) {
        if constexpr (requires { ctx.device().physical(); }) {
            if (ctx.device().physical() != VK_NULL_HANDLE) {
                vkGetPhysicalDeviceMemoryProperties(ctx.device().physical(), &memProps);
            }
        }
    }

    const bool preferLazy = (usage & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT) != 0;
    const std::uint32_t memTypeIndex =
        findAttachmentMemoryTypeIndex(memProps, memReq.memoryTypeBits, preferLazy);

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = memReq.size;
    mai.memoryTypeIndex = memTypeIndex;

    VkResult res = VK_ERROR_INITIALIZATION_FAILED;
    if constexpr (requires { ctx.allocateMemory(&mai, nullptr, outMemory); }) {
        res = ctx.allocateMemory(&mai, nullptr, outMemory);
        if (res == VK_ERROR_OUT_OF_DEVICE_MEMORY && preferLazy) {
            const auto fallbackTypeIndex =
                tryFindAttachmentMemoryTypeIndex(memProps, memReq.memoryTypeBits, false);
            if (fallbackTypeIndex && *fallbackTypeIndex != memTypeIndex) {
                mai.memoryTypeIndex = *fallbackTypeIndex;
                res = ctx.allocateMemory(&mai, nullptr, outMemory);
            }
        }
    }
    return res;
}

} // namespace vk

using vk::negotiateTransientAttachmentUsage;
using vk::findAttachmentMemoryTypeIndex;
using vk::allocateAttachmentMemoryWithLazyFallback;

} // namespace mgfx
