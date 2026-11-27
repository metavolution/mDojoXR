// mgfx/vk/Swapchain.h — VkSwapchainKHR + per-image views + depth attachment.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// In Vulkan 1.3 with dynamic rendering we no longer need VkRenderPass /
// VkFramebuffer. The swapchain therefore boils down to:
//
//     - a VkSwapchainKHR
//     - N color images (provided by the swapchain)
//     - N color image views (we create)
//     - one depth image + view (shared across all swapchain images, since
//       depth doesn't survive frame boundaries anyway)
//
// On framebuffer resize we destroy and re-create everything via `recreate()`.
//
// Format choice:
//   Color    — prefer VK_FORMAT_B8G8R8A8_SRGB (sRGB transfer) so the GPU
//              applies the encoding at store, freeing the shader to write
//              linear. Fallback to UNORM if SRGB unavailable; this means
//              the post-process pass must do the encode itself.
//   Depth    — VK_FORMAT_D32_SFLOAT (32-bit float, no stencil). D24S8 is
//              ubiquitous but D32_SFLOAT has better precision and is
//              required by Vulkan 1.0 — no stencil-availability dance.
//
// Present mode default: FIFO_KHR (vsync, always supported). MAILBOX if
// present, opt-in via CreateInfo.
// ───────────────────────────────────────────────────────────────────────────
#pragma once

#include <cstdint>
#include <vector>

#include <vulkan/vulkan.h>

namespace mgfx::vk {

class Context;

// True when the format applies the sRGB transfer function at attachment store.
[[nodiscard]] constexpr bool isSrgbFormat(VkFormat format) noexcept {
    return format == VK_FORMAT_B8G8R8A8_SRGB ||
           format == VK_FORMAT_R8G8B8A8_SRGB ||
           format == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
}

// Linear-storage presentable formats whose writer must encode sRGB itself.
[[nodiscard]] constexpr bool requiresSoftwareSrgbEncode(VkFormat format) noexcept {
    switch (format) {
        case VK_FORMAT_B8G8R8A8_UNORM:
        case VK_FORMAT_R8G8B8A8_UNORM:
        case VK_FORMAT_A8B8G8R8_UNORM_PACK32:
        case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
        case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
            return true;
        default:
            return false;
    }
}

class Swapchain {
public:
    struct CreateInfo {
        bool preferMailbox     = false;
        // Uncapped presentation (may tear): takes precedence over MAILBOX
        // when available. For profiling/capture runs where vsync wait must
        // not mask the true render cost.
        bool preferImmediate   = false;
        VkFormat preferredColor = VK_FORMAT_B8G8R8A8_SRGB;
        VkFormat preferredDepth = VK_FORMAT_D32_SFLOAT;
    };

    explicit Swapchain(Context& ctx);
    Swapchain(Context& ctx, const CreateInfo& info);
    ~Swapchain();
    Swapchain(const Swapchain&)            = delete;
    Swapchain& operator=(const Swapchain&) = delete;
    Swapchain(Swapchain&&)                 = delete;
    Swapchain& operator=(Swapchain&&)      = delete;

    VkSwapchainKHR handle() const noexcept { return m_swapchain; }

    VkFormat colorFormat() const noexcept { return m_colorFormat; }
    [[nodiscard]] bool isSrgbTarget() const noexcept { return isSrgbFormat(m_colorFormat); }
    // Usage granted to the current allocation; zero when no swapchain exists.
    VkImageUsageFlags imageUsage() const noexcept { return m_imageUsage; }
    VkFormat depthFormat() const noexcept { return m_depthFormat; }

    VkExtent2D extent() const noexcept { return m_extent; }
    // Monotonic identity of fully-created native allocations. Zero means no
    // drawable swapchain has completed creation yet.
    std::uint64_t generation() const noexcept { return m_generation; }

    std::uint32_t imageCount() const noexcept {
        return static_cast<std::uint32_t>(m_images.size());
    }

    VkImage     image(std::uint32_t i)     const noexcept { return m_images[i]; }
    VkImageView imageView(std::uint32_t i) const noexcept { return m_views[i]; }

    VkImage     depthImage()     const noexcept { return m_depthImage;     }
    VkImageView depthImageView() const noexcept { return m_depthView;      }

    VkPresentModeKHR presentMode() const noexcept { return m_presentMode; }

    // Optional swapchain_maintenance1 retirement evidence. These fences prove
    // when WSI resources may be safely reused/destroyed; they do not prove
    // visible display completion.
    bool usesExplicitPresentRetirement() const noexcept;
    [[nodiscard]] const char* presentationRetirementModeName() const noexcept;
    void preparePresentRetirement(VkPresentInfoKHR& presentInfo,
                                  std::uint32_t imageIndex);
    void completePresentRetirement(VkResult presentResult) noexcept;
    [[nodiscard]] VkResult retirePresentationsChecked() noexcept;
    // Retire presentation-engine use of the current native generation. When
    // maintenance1 fences exist, use their exact evidence; otherwise wait only
    // the present queue instead of stalling the whole logical device.
    [[nodiscard]] VkResult retirePresentationGenerationChecked() noexcept;

    // Nonblocking recreation. False means the host is currently non-drawable;
    // and the caller should retry from a later host step.
    // Conservative compatibility path for callers without graphics-submission
    // completion evidence. It may wait the whole device before replacement.
    bool recreate();

    // Optimized path for callers (FrameLoop) that have already waited every
    // frame-slot fence that can reference the old generation. This method
    // retires only WSI presentation work before replacing the swapchain.
    // Same nonblocking contract: false means non-drawable, retry later.
    bool recreateAfterFrameRetirement();

    // Release every native object whose lifetime is tied to the current
    // VkSurfaceKHR. FrameLoop must retire device and presentation work first;
    // Context owns destruction/replacement of the surface itself.
    void releaseNativeResourcesForSurfaceReplacement() noexcept;

private:
    void   create();
    void   destroy() noexcept;

    Context*  m_ctx        = nullptr;
    CreateInfo m_info{};

    VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
    VkImageUsageFlags m_imageUsage = 0;
    VkFormat       m_colorFormat = VK_FORMAT_UNDEFINED;
    VkFormat       m_depthFormat = VK_FORMAT_UNDEFINED;
    VkExtent2D     m_extent      = {0, 0};
    std::uint64_t  m_generation  = 0;
    VkPresentModeKHR m_presentMode = VK_PRESENT_MODE_FIFO_KHR;

    std::vector<VkImage>     m_images;
    std::vector<VkImageView> m_views;

    // Image-indexed and fixed for one native swapchain generation. Reuse waits
    // only when the same image returns before its previous fence was retired.
    std::vector<VkFence> m_presentFences;
    std::vector<std::uint8_t> m_presentFenceArmed;
    std::uint32_t m_preparedPresentImage = UINT32_MAX;
#if defined(VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)
    VkSwapchainPresentFenceInfoKHR m_presentFenceInfoKhr{};
#endif
#if defined(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)
    VkSwapchainPresentFenceInfoEXT m_presentFenceInfoExt{};
#endif

    VkImage        m_depthImage  = VK_NULL_HANDLE;
    VkDeviceMemory m_depthMemory = VK_NULL_HANDLE;
    VkImageView    m_depthView   = VK_NULL_HANDLE;
};

}  // namespace mgfx::vk
