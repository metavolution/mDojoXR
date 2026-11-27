// Swapchain.cpp — VkSwapchainKHR + image views + depth attachment.

#include "mgfx/vk/Swapchain.h"
#include "mgfx/vk/PresentModePolicy.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Common.h"

#include <algorithm>
#include <stdexcept>
#include <vector>

namespace mgfx::vk {

namespace {

void checkNativeResult(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) {
        throwVk(operation, result, __FILE__, __LINE__);
    }
}

template <typename T, typename QueryFn>
std::vector<T> queryNativeList(QueryFn&& query, const char* operation) {
    for (;;) {
        std::uint32_t count = 0;
        checkNativeResult(query(&count, nullptr), operation);
        if (count == 0) return {};

        std::vector<T> result(count);
        const VkResult status = query(&count, result.data());
        if (status == VK_INCOMPLETE) continue;
        checkNativeResult(status, operation);
        result.resize(count);
        return result;
    }
}

VkSurfaceFormatKHR pickSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& fs,
                                      VkFormat preferred) {
    // First pass: exact preferred + sRGB nonlinear color space.
    for (auto& f : fs) {
        if (f.format == preferred && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            return f;
        }
    }
    // Second pass: if an sRGB format was requested (the default), accept any
    // 8-bit sRGB format; otherwise accept any 8-bit UNORM format matching the
    // requested encoding class.
    if (isSrgbFormat(preferred)) {
        for (auto& f : fs) {
            if (f.format == VK_FORMAT_B8G8R8A8_SRGB || f.format == VK_FORMAT_R8G8B8A8_SRGB) {
                return f;
            }
        }
    } else {
        for (auto& f : fs) {
            if (f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) {
                return f;
            }
        }
    }
    // Fallback: whatever the driver gave us first.
    if (fs.empty()) {
        throw std::runtime_error(
            "Swapchain: surface reported no compatible formats");
    }
    return fs.front();
}

VkExtent2D pickExtent(const VkSurfaceCapabilitiesKHR& caps,
                      int fbWidth, int fbHeight) {
    if (fbWidth <= 0 || fbHeight <= 0) return {0, 0};
    if (caps.currentExtent.width != UINT32_MAX) {
        return caps.currentExtent;
    }
    VkExtent2D actual{
        static_cast<std::uint32_t>(fbWidth),
        static_cast<std::uint32_t>(fbHeight),
    };
    actual.width  = std::clamp(actual.width,
                                caps.minImageExtent.width,
                                caps.maxImageExtent.width);
    actual.height = std::clamp(actual.height,
                                caps.minImageExtent.height,
                                caps.maxImageExtent.height);
    return actual;
}

bool presentOperationsWereEnqueued(VkResult result) noexcept {
    switch (result) {
        case VK_SUCCESS:
        case VK_SUBOPTIMAL_KHR:
        case VK_ERROR_OUT_OF_DATE_KHR:
        case VK_ERROR_SURFACE_LOST_KHR:
            return true;
        default:
            return false;
    }
}

template <typename Ctx>
VkResult allocateContextMemory(Ctx& ctx,
                               const VkMemoryAllocateInfo* mai,
                               const VkAllocationCallbacks* callbacks,
                               VkDeviceMemory* memory) {
    if constexpr (requires { ctx.allocateMemory(mai, callbacks, memory); }) {
        return ctx.allocateMemory(mai, callbacks, memory);
    } else {
        return vkAllocateMemory(ctx.device().logical(), mai, callbacks, memory);
    }
}

template <typename Ctx>
void freeContextMemory(Ctx& ctx, VkDeviceMemory memory) noexcept {
    if constexpr (requires { ctx.freeMemory(memory); }) {
        ctx.freeMemory(memory);
    } else {
        vkFreeMemory(ctx.device().logical(), memory, nullptr);
    }
}

template <typename Dev>
VkResult waitPresentQueueIdle(Dev& dev, VkQueue presentQueue) noexcept {
    if constexpr (requires { dev.lockPresentQueue(); }) {
        const auto queueAccess = dev.lockPresentQueue();
        return vkQueueWaitIdle(presentQueue);
    } else {
        return vkQueueWaitIdle(presentQueue);
    }
}

}  // namespace

Swapchain::Swapchain(Context& ctx) : Swapchain(ctx, CreateInfo{}) {}

Swapchain::Swapchain(Context& ctx, const CreateInfo& info)
    : m_ctx(&ctx), m_info(info) {
    try {
        create();
    } catch (...) {
        destroy();
        throw;
    }
}

Swapchain::~Swapchain() {
    // GPU work and presentation-engine work are separate retirement domains.
    // Teardown remains noexcept; device loss still permits handle destruction.
    if (m_ctx && m_ctx->device().logical() != VK_NULL_HANDLE &&
        m_ctx->device().waitIdleChecked() == VK_SUCCESS) {
        (void)retirePresentationsChecked();
    }
    destroy();
}

void Swapchain::create() {
    auto& dev = m_ctx->device();
    VkSurfaceKHR surface = m_ctx->surface().handle();

    // Surface capabilities.
    VkSurfaceCapabilitiesKHR caps{};
    checkNativeResult(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
        dev.physical(), surface, &caps),
        "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");

    // Surface formats.
    const auto fs = queryNativeList<VkSurfaceFormatKHR>(
        [&](std::uint32_t* count, VkSurfaceFormatKHR* data) {
            return vkGetPhysicalDeviceSurfaceFormatsKHR(
                dev.physical(), surface, count, data);
        },
        "vkGetPhysicalDeviceSurfaceFormatsKHR");
    auto pickedFormat = pickSurfaceFormat(fs, m_info.preferredColor);
    m_colorFormat = pickedFormat.format;
    // Compatibility metadata is useful even when a zero-sized host defers the
    // native allocation.
    m_depthFormat = m_info.preferredDepth;

    // Present modes.
    const auto pms = queryNativeList<VkPresentModeKHR>(
        [&](std::uint32_t* count, VkPresentModeKHR* data) {
            return vkGetPhysicalDeviceSurfacePresentModesKHR(
                dev.physical(), surface, count, data);
        },
        "vkGetPhysicalDeviceSurfacePresentModesKHR");
    if (pms.empty()) {
        throw std::runtime_error("Swapchain: surface reported no present modes");
    }
    m_presentMode = selectPresentMode(pms, m_info.preferMailbox, m_info.preferImmediate);

    auto [fbW, fbH] = m_ctx->framebufferSize();
    m_extent = pickExtent(caps, fbW, fbH);
    if (m_extent.width == 0 || m_extent.height == 0) {
        // Window minimized — caller should retry next frame.
        return;
    }

    std::uint32_t imageCount = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && imageCount > caps.maxImageCount) {
        imageCount = caps.maxImageCount;
    }

    VkSwapchainCreateInfoKHR sci{};
    sci.sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    sci.surface          = surface;
    sci.minImageCount    = imageCount;
    sci.imageFormat      = pickedFormat.format;
    sci.imageColorSpace  = pickedFormat.colorSpace;
    sci.imageExtent      = m_extent;
    sci.imageArrayLayers = 1;
    sci.imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
                         | VK_IMAGE_USAGE_TRANSFER_DST_BIT;  // allow blit/clear
    if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) {
        sci.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;   // CPU readback (FrameLoop::requestCapture)
    }

    auto qf = dev.queueFamilies();
    std::uint32_t fams[2] = { qf.graphics, qf.present };
    if (qf.graphics == qf.present) {
        sci.imageSharingMode      = VK_SHARING_MODE_EXCLUSIVE;
    } else {
        sci.imageSharingMode      = VK_SHARING_MODE_CONCURRENT;
        sci.queueFamilyIndexCount = 2;
        sci.pQueueFamilyIndices   = fams;
    }

    sci.preTransform   = caps.currentTransform;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode    = m_presentMode;
    sci.clipped        = VK_TRUE;
    sci.oldSwapchain   = VK_NULL_HANDLE;

    VK_CHECK(vkCreateSwapchainKHR(dev.logical(), &sci, nullptr, &m_swapchain));
    m_imageUsage = sci.imageUsage;

    // Pull color images + create views.
    m_images = queryNativeList<VkImage>(
        [&](std::uint32_t* count, VkImage* data) {
            return vkGetSwapchainImagesKHR(
                dev.logical(), m_swapchain, count, data);
        },
        "vkGetSwapchainImagesKHR");
    const std::uint32_t actualCount =
        static_cast<std::uint32_t>(m_images.size());
    if (actualCount == 0) {
        throw std::runtime_error(
            "Swapchain: native allocation exposed no images");
    }

    m_views.resize(actualCount);
    for (std::uint32_t i = 0; i < actualCount; ++i) {
        VkImageViewCreateInfo ivi{};
        ivi.sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivi.image    = m_images[i];
        ivi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivi.format   = m_colorFormat;
        ivi.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        ivi.subresourceRange.baseMipLevel   = 0;
        ivi.subresourceRange.levelCount     = 1;
        ivi.subresourceRange.baseArrayLayer = 0;
        ivi.subresourceRange.layerCount     = 1;
        VK_CHECK(vkCreateImageView(dev.logical(), &ivi, nullptr, &m_views[i]));
    }

    // Allocate one depth image, shared across swapchain images.

    VkImageCreateInfo ici{};
    ici.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType     = VK_IMAGE_TYPE_2D;
    ici.format        = m_depthFormat;
    ici.extent        = { m_extent.width, m_extent.height, 1 };
    ici.mipLevels     = 1;
    ici.arrayLayers   = 1;
    ici.samples       = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling        = VK_IMAGE_TILING_OPTIMAL;
    // SAMPLED_BIT lets the post-pass SSAO sample this image after the
    // opaque pass writes it (Phase 3.5). Costs no extra memory; only
    // adds a usage bit so the driver picks a tile-friendly layout.
    ici.usage         = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                      | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VK_CHECK(vkCreateImage(dev.logical(), &ici, nullptr, &m_depthImage));

    VkMemoryRequirements memReq{};
    vkGetImageMemoryRequirements(dev.logical(), m_depthImage, &memReq);

    VkMemoryAllocateInfo mai{};
    mai.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize  = memReq.size;
    mai.memoryTypeIndex = findMemoryType(dev.memoryProps(), memReq.memoryTypeBits,
                                          VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK_CHECK(allocateContextMemory(*m_ctx, &mai, nullptr, &m_depthMemory));
    VK_CHECK(vkBindImageMemory(dev.logical(), m_depthImage, m_depthMemory, 0));

    VkImageViewCreateInfo divi{};
    divi.sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    divi.image    = m_depthImage;
    divi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    divi.format   = m_depthFormat;
    divi.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_DEPTH_BIT;
    divi.subresourceRange.baseMipLevel   = 0;
    divi.subresourceRange.levelCount     = 1;
    divi.subresourceRange.baseArrayLayer = 0;
    divi.subresourceRange.layerCount     = 1;
    VK_CHECK(vkCreateImageView(dev.logical(), &divi, nullptr, &m_depthView));

    if (dev.supportsSwapchainPresentFences()) {
        m_presentFences.assign(actualCount, VK_NULL_HANDLE);
        m_presentFenceArmed.assign(actualCount, 0U);
        VkFenceCreateInfo fci{};
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        for (auto& fence : m_presentFences) {
            // Present fences must be unsignaled when passed to QueuePresent.
            VK_CHECK(vkCreateFence(dev.logical(), &fci, nullptr, &fence));
        }
    }
    ++m_generation;
}

void Swapchain::destroy() noexcept {
    m_imageUsage = 0;
    m_extent = {0, 0};
    if (!m_ctx) return;
    auto dev = m_ctx->device().logical();
    if (dev == VK_NULL_HANDLE) return;

    for (auto fence : m_presentFences) {
        if (fence) vkDestroyFence(dev, fence, nullptr);
    }
    m_presentFences.clear();
    m_presentFenceArmed.clear();
    m_preparedPresentImage = UINT32_MAX;

    if (m_depthView)   { vkDestroyImageView(dev, m_depthView, nullptr);   m_depthView = VK_NULL_HANDLE; }
    if (m_depthImage)  { vkDestroyImage(dev, m_depthImage, nullptr);      m_depthImage = VK_NULL_HANDLE; }
    if (m_depthMemory) { freeContextMemory(*m_ctx, m_depthMemory);        m_depthMemory = VK_NULL_HANDLE; }

    for (auto v : m_views) {
        if (v) vkDestroyImageView(dev, v, nullptr);
    }
    m_views.clear();
    m_images.clear();

    if (m_swapchain) { vkDestroySwapchainKHR(dev, m_swapchain, nullptr); m_swapchain = VK_NULL_HANDLE; }
}

bool Swapchain::usesExplicitPresentRetirement() const noexcept {
    return m_ctx && m_ctx->device().supportsSwapchainPresentFences();
}

const char* Swapchain::presentationRetirementModeName() const noexcept {
    if (!m_ctx) return "present-queue-idle-fallback";
    switch (m_ctx->device().swapchainMaintenanceApi()) {
        case SwapchainMaintenanceApi::Khr: return "maintenance1-khr";
        case SwapchainMaintenanceApi::Ext: return "maintenance1-ext";
        case SwapchainMaintenanceApi::None: return "present-queue-idle-fallback";
    }
    return "present-queue-idle-fallback";
}

void Swapchain::preparePresentRetirement(VkPresentInfoKHR& presentInfo,
                                         std::uint32_t imageIndex) {
    m_preparedPresentImage = UINT32_MAX;
    if (m_presentFences.empty()) return;
    if (presentInfo.swapchainCount != 1U || presentInfo.pSwapchains == nullptr ||
        presentInfo.pImageIndices == nullptr) {
        throw std::logic_error(
            "Swapchain: explicit present retirement requires one presented swapchain");
    }
    if (imageIndex >= m_presentFences.size() ||
        imageIndex >= m_presentFenceArmed.size()) {
        throw std::out_of_range(
            "Swapchain: present image index exceeds retirement fence storage");
    }

    auto& dev = m_ctx->device();
    VkFence fence = m_presentFences[imageIndex];
    if (m_presentFenceArmed[imageIndex] != 0U) {
        VK_CHECK(vkWaitForFences(dev.logical(), 1, &fence, VK_TRUE, UINT64_MAX));
        m_presentFenceArmed[imageIndex] = 0U;
        VK_CHECK(vkResetFences(dev.logical(), 1, &fence));
    }

    m_preparedPresentImage = imageIndex;
    switch (dev.swapchainMaintenanceApi()) {
#if defined(VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)
        case SwapchainMaintenanceApi::Khr:
            m_presentFenceInfoKhr = {};
            m_presentFenceInfoKhr.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR;
            m_presentFenceInfoKhr.pNext = presentInfo.pNext;
            m_presentFenceInfoKhr.swapchainCount = presentInfo.swapchainCount;
            m_presentFenceInfoKhr.pFences = &m_presentFences[imageIndex];
            presentInfo.pNext = &m_presentFenceInfoKhr;
            return;
#endif
#if defined(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)
        case SwapchainMaintenanceApi::Ext:
            m_presentFenceInfoExt = {};
            m_presentFenceInfoExt.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT;
            m_presentFenceInfoExt.pNext = presentInfo.pNext;
            m_presentFenceInfoExt.swapchainCount = presentInfo.swapchainCount;
            m_presentFenceInfoExt.pFences = &m_presentFences[imageIndex];
            presentInfo.pNext = &m_presentFenceInfoExt;
            return;
#endif
        case SwapchainMaintenanceApi::None:
            break;
    }
    m_preparedPresentImage = UINT32_MAX;
    throw std::logic_error(
        "Swapchain: present fences allocated without a maintenance API");
}

void Swapchain::completePresentRetirement(VkResult presentResult) noexcept {
    if (m_preparedPresentImage == UINT32_MAX) return;
    const std::uint32_t imageIndex = m_preparedPresentImage;
    m_preparedPresentImage = UINT32_MAX;
    if (imageIndex >= m_presentFenceArmed.size()) return;
    m_presentFenceArmed[imageIndex] =
        presentOperationsWereEnqueued(presentResult) ? 1U : 0U;
}

VkResult Swapchain::retirePresentationsChecked() noexcept {
    if (!m_ctx || m_presentFences.empty()) return VK_SUCCESS;
    const VkDevice dev = m_ctx->device().logical();
    if (dev == VK_NULL_HANDLE) return VK_ERROR_INITIALIZATION_FAILED;

    for (std::size_t i = 0; i < m_presentFences.size(); ++i) {
        if (i >= m_presentFenceArmed.size() || m_presentFenceArmed[i] == 0U) continue;
        VkFence fence = m_presentFences[i];
        const VkResult result = vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX);
        if (result != VK_SUCCESS) return result;
        m_presentFenceArmed[i] = 0U;
    }
    return VK_SUCCESS;
}

VkResult Swapchain::retirePresentationGenerationChecked() noexcept {
    if (!m_ctx) return VK_ERROR_INITIALIZATION_FAILED;
    if (m_swapchain == VK_NULL_HANDLE) return VK_SUCCESS;
    if (usesExplicitPresentRetirement()) {
        return retirePresentationsChecked();
    }
    const VkQueue presentQueue = m_ctx->device().presentQueue();
    if (presentQueue == VK_NULL_HANDLE) return VK_ERROR_INITIALIZATION_FAILED;
    return waitPresentQueueIdle(m_ctx->device(), presentQueue);
}

bool Swapchain::recreate() {
    if (!m_ctx) return false;

    // The application owns event pumping. Never block the render lifecycle
    // waiting for a window restore.
    const auto [w, h] = m_ctx->framebufferSize();
    if (w <= 0 || h <= 0) return false;

    // Compatibility callers provide no per-frame completion evidence. Device
    // work and presentation-engine resource use retire through distinct
    // evidence; zero-start recovery has no old allocation and avoids this
    // device-wide boundary entirely. recreateAfterFrameRetirement() then
    // retires presentation work before replacement.
    if (m_swapchain != VK_NULL_HANDLE) {
        VK_CHECK(m_ctx->device().waitIdleChecked());
    }
    return recreateAfterFrameRetirement();
}

bool Swapchain::recreateAfterFrameRetirement() {
    if (!m_ctx) return false;

    // Event pumping belongs to the host. A zero-sized surface simply defers
    // recreation until a later presentation opportunity.
    const auto [w, h] = m_ctx->framebufferSize();
    if (w <= 0 || h <= 0) return false;

    if (m_swapchain != VK_NULL_HANDLE) {
        // Graphics submissions were retired by the caller. Presentation-engine
        // ownership is a separate lifetime domain and gets the narrowest
        // available completion proof here.
        VK_CHECK(retirePresentationGenerationChecked());
    }

    destroy();
    try {
        create();
    } catch (...) {
        destroy();
        throw;
    }
    return m_swapchain != VK_NULL_HANDLE;
}

void Swapchain::releaseNativeResourcesForSurfaceReplacement() noexcept {
    destroy();
}

}  // namespace mgfx::vk
