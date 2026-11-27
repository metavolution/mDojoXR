// Declared engine baseline: mGFX-v0.2.0-alpha01 (2026-11-10).
// mgfx/vk/Context.h — Vulkan instance, surface, physical device, logical device.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// We split the Vulkan setup into four RAII types that compose:
//
//     Window       (optional GLFW handle)
//     Instance     (VkInstance + debug messenger)
//     Surface      (optional VkSurfaceKHR for native WSI)
//     Device       (VkPhysicalDevice + VkDevice + queues)
//
// Why split? Each has a clear lifetime contract:
//   - Instance must outlive Surface
//   - Surface must outlive Device
//   - Device must outlive every pipeline / buffer / image / fence
//
// Context owns these RAII objects in unique_ptrs and resets them by normal
// member destruction order: Device dies before Surface, Surface before
// Instance, and the optional Window last.
//
// `Context` is the convenience aggregate that owns all four and wires up
// construction in the correct order. For a simple desktop demo you just
// say `Context ctx({ .width = 1280, .height = 720 });` and get a GLFW
// window. Platform hosts can instead provide the instance extensions,
// a surface factory, and framebuffer-size callbacks; this is the narrow
// seam future Android code needs without changing Device/Swapchain.
//
// Vulkan 1.3 features we *require* (queried during physical-device pick,
// fail to construct otherwise):
//   - dynamicRendering          (Vk1.3 — replaces VkRenderPass / VkFramebuffer)
//   - synchronization2          (Vk1.3 — vkCmdPipelineBarrier2 + VkDependencyInfo)
//   - timelineSemaphore         (Vk1.2)
//   - bufferDeviceAddress       (Vk1.2 — for VMA-flavored allocation)
//   - descriptorIndexing        (Vk1.2 — for set-1 texture array)
// ───────────────────────────────────────────────────────────────────────────
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <vulkan/vulkan.h>

#include "mgfx/vk/Window.h"
#include "mgfx/vk/FragmentDensityMapPolicy.h"
#include "mgfx/vk/XRFixedFoveation.h"
#include "mgfx/vk/XRDiagnosticViewRecipe.h"
#include "mgfx/vk/XRContext.h"

namespace mgfx::vk {

struct DeviceMemoryBudgetState;
// live/peak include in-progress reservations until native allocation succeeds
// or fails; these are not driver heap-usage measurements.
struct DeviceMemoryBudgetSnapshot {
    std::uint64_t limitBytes = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t liveBytes = 0, peakBytes = 0, liveAllocations = 0;
};
// Cumulative selected helper activity, not GPU completion or residency. Each
// field is loaded independently while upload workers may still be active.
struct NativeUploadSnapshot {
    bool enabled = false;
    std::uint64_t hostStagingBytes = 0, hostDirectWriteBytes = 0, submittedBufferCopyBytes = 0;
    std::uint64_t submittedImageCopyBytes = 0, submittedImageCopiesUnknownSize = 0;
    bool saturated = false;
};
class DeviceMemoryBudgetExceeded : public std::runtime_error {
public:
    DeviceMemoryBudgetExceeded() : std::runtime_error("mGFX device-memory allocation budget exhausted") {}
};

using PhysicalDeviceUuid = std::array<std::uint8_t, VK_UUID_SIZE>;

[[nodiscard]] inline PhysicalDeviceUuid queryPhysicalDeviceUuid(
    VkPhysicalDevice physicalDevice) noexcept {
    VkPhysicalDeviceIDProperties ids{};
    ids.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
    VkPhysicalDeviceProperties2 properties{};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &ids;
    vkGetPhysicalDeviceProperties2(physicalDevice, &properties);

    PhysicalDeviceUuid uuid{};
    for (std::size_t index = 0U; index < uuid.size(); ++index) {
        uuid[index] = ids.deviceUUID[index];
    }
    return uuid;
}

// ─── Instance ─────────────────────────────────────────────────────────────
class Instance {
public:
    using CreateInstanceFn = std::function<VkResult(
        const VkInstanceCreateInfo&, VkInstance&)>;

    struct CreateInfo {
        const char* appName    = "mGFX";
        std::uint32_t appVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
        std::vector<const char*> extraExtensions;   // app/platform requirements; XR runtime augments via enable2
        bool enableValidation = true;               // auto-disabled if VK_LAYER_KHRONOS_validation absent
        CreateInstanceFn createInstance;            // optional host/XR creation authority
    };

    explicit Instance(const CreateInfo& info);
    ~Instance();
    Instance(const Instance&)            = delete;
    Instance& operator=(const Instance&) = delete;
    Instance(Instance&&)                 = delete;
    Instance& operator=(Instance&&)      = delete;

    VkInstance handle() const noexcept { return m_instance; }
    bool validationEnabled() const noexcept { return m_debugMessenger != VK_NULL_HANDLE; }

private:
    VkInstance m_instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_debugMessenger = VK_NULL_HANDLE;
};

// ─── Surface ──────────────────────────────────────────────────────────────
// Tiny RAII wrapper so the destruction ordering between Device and Instance
// works out without manual cleanup in Context's destructor.
class Surface {
public:
    Surface(VkInstance instance, VkSurfaceKHR surface);
    ~Surface();
    Surface(const Surface&)            = delete;
    Surface& operator=(const Surface&) = delete;
    Surface(Surface&&)                 = delete;
    Surface& operator=(Surface&&)      = delete;

    VkSurfaceKHR handle() const noexcept { return m_surface; }

private:
    VkInstance   m_instance = VK_NULL_HANDLE;
    VkSurfaceKHR m_surface  = VK_NULL_HANDLE;
};

enum class SurfaceReplacementStatus : std::uint8_t {
    Replaced,
    PresentQueueUnsupported,
    DeviceLost,
};

struct SurfaceReplacementOutcome {
    SurfaceReplacementStatus status = SurfaceReplacementStatus::Replaced;
    VkResult result = VK_SUCCESS;
    std::uint64_t generation = 0;

    [[nodiscard]] bool preservedDeviceUsable() const noexcept {
        return status == SurfaceReplacementStatus::Replaced;
    }
};

// ─── Device ───────────────────────────────────────────────────────────────
enum class SwapchainMaintenanceApi : std::uint8_t {
    None,
    Khr,
    Ext,
};

struct QueueFamilyIndices {
    std::uint32_t graphics = UINT32_MAX;
    std::uint32_t present  = UINT32_MAX;
    std::uint32_t transfer = UINT32_MAX;

    // Presentation is a transport capability, not a universal graphics
    // requirement. OpenXR-only contexts need graphics + transfer queues but
    // deliberately have no VkSurfaceKHR/present queue.
    [[nodiscard]] bool complete(bool requirePresent = true) const noexcept {
        return graphics != UINT32_MAX && transfer != UINT32_MAX &&
               (!requirePresent || present != UINT32_MAX);
    }
};

class Device {
public:
    using CreateDeviceFn = std::function<VkResult(
        VkPhysicalDevice, const VkDeviceCreateInfo&, VkDevice&)>;

    Device(VkInstance instance, VkSurfaceKHR surface,
           VkPhysicalDevice forcePhysicalDevice = VK_NULL_HANDLE,
           bool requirePresent = true,
           bool khrSurfaceMaintenance1Enabled = false,
           bool extSurfaceMaintenance1Enabled = false,
           CreateDeviceFn createDevice = {},
           FragmentDensityDeviceRequest fragmentDensityRequest = {},
           const PhysicalDeviceUuid* forcePhysicalDeviceUuid = nullptr,
           bool requestRayQuery = false);
    // Experimental constructor overload for callers passing forcePhysicalDeviceUuid directly.
    Device(VkInstance instance, VkSurfaceKHR surface,
           VkPhysicalDevice forcePhysicalDevice,
           const PhysicalDeviceUuid* forcePhysicalDeviceUuid,
           bool khrSurfaceMaintenance1Enabled = false,
           bool extSurfaceMaintenance1Enabled = false,
           bool requestRayQuery = false)
        : Device(instance, surface, forcePhysicalDevice, /*requirePresent=*/true,
                 khrSurfaceMaintenance1Enabled, extSurfaceMaintenance1Enabled,
                 {}, {}, forcePhysicalDeviceUuid, requestRayQuery) {}
    ~Device();
    Device(const Device&)            = delete;
    Device& operator=(const Device&) = delete;
    Device(Device&&)                 = delete;
    Device& operator=(Device&&)      = delete;

    VkPhysicalDevice physical() const noexcept { return m_physical; }
    VkDevice         logical()  const noexcept { return m_device;   }

    // Raw handles are borrowed for Vulkan interop. Every native submit/present/
    // queue-idle call must hold its role guard. Aliased roles share one mutex;
    // distinct queues remain independent. Guards protect host access only,
    // not GPU visibility or the lifetime of Device/caller-owned resources.
    VkQueue graphicsQueue() const noexcept { return m_graphicsQueue; }
    VkQueue presentQueue()  const noexcept { return m_presentQueue;  }
    VkQueue transferQueue() const noexcept { return m_transferQueue; }

    // Non-recursive: never nest role guards or call waitIdle while holding one.
    // Do not acquire uploader locks, invoke callbacks or wait for workers under
    // a guard. AsyncUploader's order is its batch mutex, then its queue guard.
    [[nodiscard]] std::unique_lock<std::mutex> lockGraphicsQueue() const {
        return std::unique_lock<std::mutex>(m_graphicsQueueMutex);
    }
    [[nodiscard]] std::unique_lock<std::mutex> lockTransferQueue() const {
        return std::unique_lock<std::mutex>(transferQueueMutex());
    }
    [[nodiscard]] std::unique_lock<std::mutex> lockPresentQueue() const {
        if (m_presentQueue == m_graphicsQueue) return lockGraphicsQueue();
        if (m_presentQueue == m_transferQueue) return lockTransferQueue();
        return std::unique_lock<std::mutex>(m_presentQueueMutex);
    }

    QueueFamilyIndices queueFamilies() const noexcept { return m_queueFamilies; }

    const VkPhysicalDeviceProperties& properties()        const noexcept { return m_properties; }
    const std::string&                deviceName()        const noexcept { return m_deviceName; }
    const VkPhysicalDeviceMemoryProperties& memoryProps() const noexcept { return m_memoryProps; }

    // Whether the chosen device exposed `samplerAnisotropy` and the
    // engine actually enabled it at vkCreateDevice time. Callers that
    // request `VkSamplerCreateInfo::anisotropyEnable = VK_TRUE` MUST
    // gate that on this flag — Vulkan validation rejects an enabled
    // anisotropy sampler when the feature wasn't requested. Practically
    // all desktop GPUs support it, but a few llvmpipe / mobile profiles
    // do not, so we keep the dependency soft.
    bool supportsAnisotropy() const noexcept { return m_samplerAnisotropy; }
    // Supported is queried on this physical device; enabled additionally means
    // the explicit opt-in was honored by the logical-device feature chain.
    bool rayQuerySupported() const noexcept { return m_rayQuerySupported; }
    bool rayQueryEnabled() const noexcept { return m_rayQueryEnabled; }
    const std::string& rayQueryStatusReason() const noexcept { return m_rayQueryStatusReason; }

    // True only when the feature was exposed and enabled at device creation.
    bool supportsShaderClipDistance() const noexcept { return m_shaderClipDistance; }
    // Multi-draw indirect is an optional core feature. A drawCount > 1 on
    // vkCmdDraw*Indirect is legal only when it was enabled at device creation,
    // so command coalescing must query this exact runtime fact rather than
    // infer support from maxDrawIndirectCount or device class.
    bool supportsMultiDrawIndirect() const noexcept { return m_multiDrawIndirect; }
    bool supportsDrawIndirectFirstInstance() const noexcept { return m_drawIndirectFirstInstance; }
    bool supportsAstcLdr() const noexcept { return m_textureCompressionAstcLdr; }
    bool supportsEtc2() const noexcept { return m_textureCompressionEtc2; }
    bool supportsBc() const noexcept { return m_textureCompressionBc; }
    bool supportsShaderFloat16() const noexcept { return m_shaderFloat16; }
    bool supportsSeparateDepthStencilLayouts() const noexcept { return m_separateDepthStencilLayouts; }
    bool supportsMultiview() const noexcept { return m_multiview; }
    // mGFX VRS uses VkImageUsageFlagBits::FRAGMENT_SHADING_RATE_ATTACHMENT,
    // so this means the attachment feature was both exposed and enabled at
    // vkCreateDevice time. Pipeline-only shading-rate support is insufficient.
    bool supportsFragmentShadingRate() const noexcept { return m_supportsFragmentShadingRate; }
    // Physical-device advertisement, deliberately independent of enabled KHR
    // shading-rate support. Advertisement grants no attachment permission.
    [[nodiscard]] const FragmentDensityMapCapabilities& fragmentDensityMapCapabilities() const noexcept {
        return m_fragmentDensityMapCapabilities;
    }
    // Copied successful native feature enablement, not render readiness.
    [[nodiscard]] const FragmentDensityDevicePlan& fragmentDensityDevicePlan() const noexcept {
        return m_fragmentDensityDevicePlan;
    }
    bool supportsExternalMemoryFd() const noexcept { return m_supportsExternalMemoryFd; }
    bool supportsExternalSemaphoreFd() const noexcept { return m_supportsExternalSemaphoreFd; }

    // Exact capability gate for ordinary sampled textures. This checks both
    // optimal-tiling format features and the image-creation tuple used by the
    // asset path; extension presence or a GPU name is not enough to prove a
    // native/compressed format can actually be sampled and transfer-filled.
    [[nodiscard]] bool supportsTextureFormat(
        VkFormat format,
        bool requireLinearFiltering = true) const noexcept;
    // Exact ordinary or transient optimal-tiling attachment usage at an extent.
    // Color requires blend support; callers intersect color/depth sample masks.
    // Transient image support does not imply a compatible lazy memory type.
    // Ordinary flags0 or the subsampled attachment flag only. This physical
    // query does not enable features or admit an entire foveated render scope.
    // Zero means unavailable/failed query, never optimistic device support.
    [[nodiscard]] VkSampleCountFlags attachmentSampleCounts(
        VkFormat format, VkImageUsageFlags usage, VkExtent2D extent,
        VkImageCreateFlags flags = 0) const noexcept;
    // Physical MAX depth-resolve support, independent of any image format.
    [[nodiscard]] bool supportsConservativeDepthResolve() const noexcept {
        return m_conservativeDepthResolve;
    }
    // Exact flags-zero, optimal-tiling 2D persistent attachment tuple. The
    // usage must contain exactly one attachment role, optionally sampled and/or
    // transfer source/destination. Color requires attachment blend support.
    // Zero means an invalid or unsupported tuple.
    // This is not a guarantee that a subsequent image allocation will succeed.
    [[nodiscard]] VkSampleCountFlags imageSampleCounts(
        VkFormat format, VkImageUsageFlags usage, VkExtent2D extent) const noexcept;
    // Exact 1x source and capture tuples for the opaque copy/blit pyramid.
    // Does not guarantee device-local memory or allocation success.
    [[nodiscard]] bool supportsOpaqueSceneCapture(
        VkFormat format, VkExtent2D sourceExtent, VkExtent2D captureExtent,
        std::uint32_t mipLevels, bool halfResolution,
        VkDeviceSize* maxCaptureResourceSize = nullptr) const noexcept;
    // Four-sample D32 raster input and 1x RG32F interval storage/output.
    // Checks the exact format features, usage tuples and sample limits.
    [[nodiscard]] bool supportsOpaqueDepthInterval(
        VkFormat depthFormat, VkExtent2D extent,
        VkDeviceSize* maxOutputResourceSize = nullptr) const noexcept;
    // D32 4x source and 1x depth-attachment destination with MIN resolve.
    [[nodiscard]] bool supportsCompositeTranslucentDepth(
        VkFormat depthFormat, VkExtent2D extent,
        VkDeviceSize* maxOutputResourceSize = nullptr) const noexcept;
    bool supportsSwapchainPresentFences() const noexcept {
        return m_swapchainMaintenanceApi != SwapchainMaintenanceApi::None;
    }
    SwapchainMaintenanceApi swapchainMaintenanceApi() const noexcept {
        return m_swapchainMaintenanceApi;
    }

    // External-memory support is format-specific in Vulkan. The extension
    // flag above only says the query/export entry points exist; callers that
    // create an exportable image must also validate its exact creation tuple.
    [[nodiscard]] bool supportsExternalImageFd(
        VkFormat format,
        VkImageType type,
        VkImageTiling tiling,
        VkImageUsageFlags usage,
        VkImageCreateFlags flags = 0U) const noexcept;

    // Idle excludes host access to all owned queues. The caller must first
    // quiesce producers; no worker may need to submit a still-missing dependency.
    void waitIdle() const;
    [[nodiscard]] VkResult waitIdleChecked() const noexcept;

private:
    std::mutex& transferQueueMutex() const noexcept {
        return m_transferQueue == m_graphicsQueue
            ? m_graphicsQueueMutex : m_transferQueueMutex;
    }

    mutable std::mutex m_graphicsQueueMutex;
    mutable std::mutex m_transferQueueMutex;
    mutable std::mutex m_presentQueueMutex;
    VkPhysicalDevice m_physical      = VK_NULL_HANDLE;
    VkDevice         m_device        = VK_NULL_HANDLE;
    VkQueue          m_graphicsQueue = VK_NULL_HANDLE;
    VkQueue          m_presentQueue  = VK_NULL_HANDLE;
    VkQueue          m_transferQueue = VK_NULL_HANDLE;
    QueueFamilyIndices m_queueFamilies{};

    VkPhysicalDeviceProperties       m_properties{};
    VkPhysicalDeviceMemoryProperties m_memoryProps{};
    std::string                      m_deviceName;
    bool                             m_samplerAnisotropy = false;
    bool                             m_rayQuerySupported = false;
    bool                             m_rayQueryEnabled = false;
    std::string                      m_rayQueryStatusReason = "not requested";
    bool                             m_shaderClipDistance = false;
    bool                             m_multiDrawIndirect = false;
    bool                             m_drawIndirectFirstInstance = false;
    bool                             m_textureCompressionAstcLdr = false;
    bool                             m_textureCompressionEtc2 = false;
    bool                             m_textureCompressionBc = false;
    bool                             m_shaderFloat16 = false;
    bool                             m_multiview = false;
    bool                             m_conservativeDepthResolve = false;
    bool                             m_nearestDepthResolve = false;
    bool                             m_supportsFragmentShadingRate = false;
    FragmentDensityMapCapabilities   m_fragmentDensityMapCapabilities{};
    FragmentDensityDevicePlan        m_fragmentDensityDevicePlan{};
    bool                             m_supportsExternalMemoryFd = false;
    bool                             m_supportsExternalSemaphoreFd = false;
    SwapchainMaintenanceApi          m_swapchainMaintenanceApi = SwapchainMaintenanceApi::None;
    bool                             m_separateDepthStencilLayouts = false;
};

// ─── Memory type lookup ───────────────────────────────────────────────────
// Walk the device's memory-type table and return the first index whose
// `propertyFlags` covers `want` and whose bit is set in `typeBits` (the
// `memoryTypeBits` mask returned by vkGetBufferMemoryRequirements /
// vkGetImageMemoryRequirements). This is the canonical Vulkan-spec dance
// — every buffer + image allocation does it. Lives here as one inline
// definition so vk::Buffer, vk::Image, vk::Swapchain, and the Engine_*
// translation units all agree on a single implementation.
//
// Throws if no compatible memory type exists (impossible on any conformant
// physical device for the property combinations mGFX uses, but the spec
// permits it, and silently picking the wrong type is worse).
inline std::uint32_t findMemoryType(const VkPhysicalDeviceMemoryProperties& props,
                                     std::uint32_t typeBits,
                                     VkMemoryPropertyFlags want) {
    for (std::uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) &&
            (props.memoryTypes[i].propertyFlags & want) == want) {
            return i;
        }
    }
    throw std::runtime_error("mgfx::vk::findMemoryType: no Vulkan memory type matches requested properties");
}

// ─── Context (aggregate) ──────────────────────────────────────────────────
enum class NativeSurfaceMode : std::uint8_t {
    // Desktop/platform WSI owns a VkSurfaceKHR + VkSwapchainKHR path.
    Required,
    // No native WSI surface. Intended for OpenXR compositor presentation or
    // other headless GPU work; Device must not require a present queue or
    // VK_KHR_swapchain.
    None,
};

class Context {
public:
    struct CreateInfo {
        // Every desktop mGFX demo requests this logical size unless it
        // explicitly requests a platform-specific surface.  The normal
        // desktop default is a borderless fullscreen-windowed host sized to
        // the active X11 output (xrandr), with a GLFW monitor-mode fallback.
        int  width             = 2560;
        int  height            = 1440;
        const char* title      = "mGFX";
        const char* appName    = "mGFX";
        std::uint32_t appVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
        bool enableValidation  = true;
        bool enableXR          = false;
        bool xrDiagnosticTest  = false; // Explicit synthetic rendering/capture; never default.
        XRDiagnosticViewRecipe xrDiagnosticViewRecipe = kXRDiagnosticViewRecipe;
        float xrEyeRenderScale = 1.0f; // Fixed startup allocation; independent of fidelity/AA.
        std::optional<VkExtent2D> xrFixedEyeExtent; // Exact per-eye request; requires scale 1.
        // Surface-backed WSI remains the default. OpenXR-only hosts set None
        // so Vulkan creation does not require GLFW/ANativeWindow, a present
        // queue, or VK_KHR_swapchain.
        NativeSurfaceMode nativeSurfaceMode = NativeSurfaceMode::Required;
        // Keep demos visually native to the current desktop without taking
        // exclusive display ownership.  Set false for tools that genuinely
        // need a resizable fixed-size window.
        bool desktopFullscreenWindowed = true;
        // On Linux/X11, prefer the active xrandr output mode and origin over
        // a nominal CreateInfo size.  GLFW's primary-monitor video mode is
        // the safe fallback when xrandr/X11 is unavailable.
        bool preferX11CurrentMode = true;
        void* androidVm = nullptr;
        void* androidActivity = nullptr;
        VkPhysicalDevice forcePhysicalDevice = VK_NULL_HANDLE;
        // Handle-free physical-adapter identity for reconstruction across a
        // freshly created VkInstance. Unlike VkPhysicalDevice, deviceUUID is
        // stable across instances and can also be compared with OpenCL
        // CL_DEVICE_UUID_KHR when qualifying zero-copy interoperability.
        std::optional<PhysicalDeviceUuid> forcePhysicalDeviceUuid{};
        // Directory containing compiled SPIR-V binaries. Pipeline create-info
        // paths may remain stable logical names such as "shaders/post.frag.spv";
        // Context resolves them here without relying on process cwd.
        std::filesystem::path shaderBinaryDirectory;

        // Optional platform-hosted *surface-backed* path. Leave
        // `surfaceFactory` empty for the default GLFW-owned desktop window.
        // It is invalid when nativeSurfaceMode == None. When supplied,
        // `instanceExtensions` must include VK_KHR_surface plus the platform
        // surface extension (for example VK_KHR_android_surface on Android), and
        // `framebufferSizeProvider` must return the drawable pixel extent.
        std::vector<const char*> instanceExtensions;
        std::function<VkSurfaceKHR(VkInstance)> surfaceFactory;
        std::function<std::pair<int, int>()> framebufferSizeProvider;
        std::function<bool()> shouldCloseCallback;
        std::function<void()> pollEventsCallback;
        std::function<void()> waitEventsCallback;
        std::function<bool()> consumeResizedCallback;
        // Aggregate explicit VkDeviceMemory allocations owned by this context,
        // across all heaps, including host-visible staging. WSI-owned images,
        // driver internals and external OpenCL allocations are not measurable.
        // Unlimited by default, preserving existing product admission behavior.
        std::uint64_t deviceMemoryBudgetBytes = std::numeric_limits<std::uint64_t>::max();
        // Optional aggregate admission for actual allocation size, classified
        // by Vulkan memory type: DEVICE_LOCAL counts as device, otherwise host.
        // A type with both DEVICE_LOCAL and HOST_VISIBLE counts only as device
        // (including unified memory); it is never charged twice. The token
        // lives until vkFreeMemory; empty refuses before the native call.
        std::function<std::shared_ptr<void>(std::uint64_t,std::uint64_t)> memoryReservation;
        // Opt-in counters for AsyncUploader and Buffer/Image staged helpers.
        bool collectNativeUploadCounters = false;
        // Internal creation seam only. Density currently requires XR/no WSI;
        // no product option until complete map/attachment/pipeline admission.
        FragmentDensityDeviceRequest fragmentDensityRequest{};
        std::optional<XRFixedFoveationRequest> xrFixedFoveation;
        // Explicit host requirement; enableXR alone keeps optional fallback.
        bool requireXR = false;
        // Optional persistent VkPipelineCache file path (load on init, atomic write on shutdown).
        std::string pipelineCachePath{};
        float xrDisplayRefreshRateHz = 0.0f; // Optional explicit display refresh target (72/80/90/120 Hz).
        bool windowVisible = true; // Owned desktop WSI only; false never maps/focuses a window.
        // Optional static-ray consumers. Unsupported devices keep the ordinary
        // raster device; query Device's actual enabled result and reason.
        bool requestRayQuery = false;
    };

    explicit Context(const CreateInfo& info);
    Context() : Context(CreateInfo{}) {}
    ~Context();

    Context(const Context&)            = delete;
    Context& operator=(const Context&) = delete;

    // Field accessors. Order is "logical use order" not declaration order.
    bool hasWindow() const noexcept { return static_cast<bool>(m_window); }
    Window&         window();
    const Window&   window() const;
    Instance&       instance()        noexcept { return *m_instance; }
    const Instance& instance()  const noexcept { return *m_instance; }
    [[nodiscard]] bool hasSurface() const noexcept { return static_cast<bool>(m_surface); }
    Surface&        surface();
    const Surface&  surface() const;
    Device&         device()          noexcept { return *m_device; }
    const Device&   device()    const noexcept { return *m_device; }

    // Thread-safe admission of the driver's actual allocation requirements.
    // A successful allocation remains charged until freeMemory completes.
    [[nodiscard]] VkResult allocateMemory(const VkMemoryAllocateInfo* info,
        const VkAllocationCallbacks* callbacks, VkDeviceMemory* memory) const;
    void freeMemory(VkDeviceMemory memory, const VkAllocationCallbacks* callbacks = nullptr) const noexcept;
    [[nodiscard]] DeviceMemoryBudgetSnapshot deviceMemoryBudgetSnapshot() const noexcept;
    [[nodiscard]] NativeUploadSnapshot nativeUploadSnapshot() const noexcept;
    // Internal accounting seams. Record writes after memcpy and copies only
    // after a successful native queue submission; never on command recording.
    void recordNativeUploadHostStaging(std::uint64_t bytes) const noexcept;
    void recordNativeUploadHostDirectWrite(std::uint64_t bytes) const noexcept;
    void recordNativeUploadBufferCopy(std::uint64_t bytes) const noexcept;
    void recordNativeUploadImageCopy(std::uint64_t bytes, bool sizeKnown = true) const noexcept;
    
    VkPipelineCache pipelineCache() const noexcept { return m_pipelineCache; }
    
    bool            hasXR() const noexcept { return m_xrContext && m_xrContext->isValid(); }
    XRContext*      xrContext()       noexcept { return m_xrContext.get(); }
    const XRContext* xrContext() const noexcept { return m_xrContext.get(); }
    class XRSwapchain* xrSwapchain()  noexcept { return m_xrSwapchain.get(); }
    const class XRSwapchain* xrSwapchain() const noexcept { return m_xrSwapchain.get(); }

    std::pair<int, int> framebufferSize() const;
    bool shouldClose() const;
    void pollEvents() const;
    void waitEvents() const;
    bool consumeResizedFlag();

    [[nodiscard]] const std::filesystem::path& shaderBinaryDirectory() const noexcept {
        return m_shaderBinaryDirectory;
    }
    [[nodiscard]] std::filesystem::path resolveShaderPath(
        const std::filesystem::path& requested) const;

    // Publish a fresh platform surface after every resource referencing the
    // old surface has been retired. Native surface replacement cannot promise
    // rollback on every platform, so the new surface is retained even when
    // the preserved present queue is unsupported; device reconstruction then
    // has the correct surface generation against which to select queues.
    [[nodiscard]] SurfaceReplacementOutcome replaceSurfaceForPresentation();
    [[nodiscard]] std::uint64_t surfaceGeneration() const noexcept {
        return m_surfaceGeneration;
    }

private:
    [[nodiscard]] VkSurfaceKHR createPlatformSurface() const;

    // Normal shutdown is explicit in ~Context; constructor unwinding uses
    // reverse declaration order. XR must outlive even a partial Vulkan island.
    std::unique_ptr<Window>   m_window;
    std::unique_ptr<XRContext> m_xrContext;
    std::unique_ptr<Instance> m_instance;
    std::unique_ptr<Surface>  m_surface;
    std::unique_ptr<Device>   m_device;
    std::unique_ptr<class XRSwapchain> m_xrSwapchain;
    std::function<VkSurfaceKHR(VkInstance)> m_surfaceFactory;
    std::function<std::pair<int, int>()> m_framebufferSizeProvider;
    std::function<bool()>                m_shouldCloseCallback;
    std::function<void()>                m_pollEventsCallback;
    std::function<void()>                m_waitEventsCallback;
    std::function<bool()>                m_consumeResizedCallback;
    std::filesystem::path                m_shaderBinaryDirectory;
    std::uint64_t                        m_surfaceGeneration = 0;
    std::shared_ptr<DeviceMemoryBudgetState> m_memoryBudget;
    std::function<std::shared_ptr<void>(std::uint64_t, std::uint64_t)> m_memoryReservation;
    bool m_collectNativeUploadCounters = false;
    mutable std::atomic<std::uint64_t> m_uploadHostBytes{0}, m_uploadDirectBytes{0}, m_uploadBufferBytes{0}, m_uploadImageBytes{0}, m_uploadUnknownImages{0};
    mutable std::atomic<bool> m_uploadCounterSaturated{false};
    
    // [EDUCATIONAL] A pipeline cache allows the Vulkan driver to reuse compiled shader
    // bytecodes and internal pipeline state objects across frame loop runs or identical 
    // configurations, massively accelerating application startup time and reducing stutter.
    std::string                          m_pipelineCachePath;
    VkPipelineCache                      m_pipelineCache = VK_NULL_HANDLE;
};

}  // namespace mgfx::vk
