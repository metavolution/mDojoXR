#include "mgfx/vk/CheckedRetirement.h"
// Context.cpp — Instance + Surface + Device implementations.

#include "mgfx/vk/Context.h"
#include "mgfx/Version.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/XRSwapchain.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace mgfx::vk {

namespace {

struct PipelineCacheDiskHeader {
    std::uint32_t magic;
    std::uint32_t version;
    std::uint32_t vendorID;
    std::uint32_t deviceID;
    std::uint8_t pipelineCacheUUID[VK_UUID_SIZE];
};
static_assert(sizeof(PipelineCacheDiskHeader) == 32);

constexpr std::uint32_t kPipelineCacheMagic = 0x4D475043u;  // "MGPC"
constexpr std::uint32_t kPipelineCacheVersion = 1u;
constexpr std::size_t kMaxPipelineCacheBytes = 64u * 1024u * 1024u;

[[nodiscard]] std::vector<std::uint8_t> loadValidatedPipelineCache(
    const std::string& path,
    const VkPhysicalDeviceProperties& props) noexcept {
    if (path.empty()) return {};
    try {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec) || ec) return {};
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in) return {};
        const auto fileSize = in.tellg();
        if (fileSize <= static_cast<std::streamoff>(sizeof(PipelineCacheDiskHeader)) ||
            static_cast<std::size_t>(fileSize) > kMaxPipelineCacheBytes) {
            return {};
        }
        in.seekg(0, std::ios::beg);
        PipelineCacheDiskHeader hdr{};
        if (!in.read(reinterpret_cast<char*>(&hdr), sizeof(hdr))) return {};
        if (hdr.magic != kPipelineCacheMagic || hdr.version != kPipelineCacheVersion ||
            hdr.vendorID != props.vendorID || hdr.deviceID != props.deviceID ||
            std::memcmp(hdr.pipelineCacheUUID, props.pipelineCacheUUID, VK_UUID_SIZE) != 0) {
            return {};
        }
        const std::size_t payloadSize =
            static_cast<std::size_t>(fileSize) - sizeof(PipelineCacheDiskHeader);
        std::vector<std::uint8_t> payload(payloadSize);
        if (!in.read(reinterpret_cast<char*>(payload.data()),
                     static_cast<std::streamsize>(payloadSize))) {
            return {};
        }
        return payload;
    } catch (...) {
        return {};
    }
}

void savePipelineCacheAtomically(
    const std::string& path,
    VkDevice device,
    VkPipelineCache cache,
    const VkPhysicalDeviceProperties& props) noexcept {
    if (path.empty() || device == VK_NULL_HANDLE || cache == VK_NULL_HANDLE) return;
    try {
        std::size_t cacheSize = 0;
        if (vkGetPipelineCacheData(device, cache, &cacheSize, nullptr) != VK_SUCCESS ||
            cacheSize == 0 || cacheSize > kMaxPipelineCacheBytes) {
            return;
        }
        std::vector<std::uint8_t> data(cacheSize);
        if (vkGetPipelineCacheData(device, cache, &cacheSize, data.data()) != VK_SUCCESS ||
            cacheSize == 0) {
            return;
        }
        data.resize(cacheSize);

        std::error_code ec;
        const std::filesystem::path target(path);
        if (const auto parent = target.parent_path(); !parent.empty()) {
            std::filesystem::create_directories(parent, ec);
            if (ec) return;
        }
        const std::filesystem::path tmpPath(path + ".tmp");
        {
            std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
            if (!out) return;
            PipelineCacheDiskHeader hdr{};
            hdr.magic = kPipelineCacheMagic;
            hdr.version = kPipelineCacheVersion;
            hdr.vendorID = props.vendorID;
            hdr.deviceID = props.deviceID;
            std::memcpy(hdr.pipelineCacheUUID, props.pipelineCacheUUID, VK_UUID_SIZE);
            out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
            out.write(reinterpret_cast<const char*>(data.data()),
                      static_cast<std::streamsize>(data.size()));
            out.flush();
            if (!out.good()) {
                out.close();
                std::filesystem::remove(tmpPath, ec);
                return;
            }
        }
        std::filesystem::rename(tmpPath, target, ec);
        if (ec) {
            std::filesystem::remove(tmpPath, ec);
        }
    } catch (...) {
    }
}

}  // namespace

#ifdef ANDROID
// Defined in AndroidVulkan13Shims.cpp (Vulkan 1.3 entry-point forwarding).
void setAndroidShimInstance(VkInstance instance) noexcept;
#endif

struct DeviceMemoryLease;
struct DeviceMemoryBudgetState {
    explicit DeviceMemoryBudgetState(std::uint64_t limit) : limitBytes(limit) {}
    mutable std::mutex mutex;
    std::uint64_t limitBytes, liveBytes = 0, peakBytes = 0, liveAllocations = 0;
    std::unordered_map<VkDeviceMemory, std::shared_ptr<DeviceMemoryLease>> allocations;
};
struct DeviceMemoryLease {
    std::weak_ptr<DeviceMemoryBudgetState> budget;
    std::uint64_t bytes = 0;
    bool admitted = false;
    std::shared_ptr<void> aggregateReservation;
    ~DeviceMemoryLease() {
        if (!admitted) return;
        if (auto state = budget.lock()) {
            std::lock_guard lock(state->mutex);
            state->liveBytes -= bytes;
            --state->liveAllocations;
        }
    }
};


// ─── debug-utils messenger ────────────────────────────────────────────────
namespace {

VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(
        VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT /*types*/,
        const VkDebugUtilsMessengerCallbackDataEXT* data,
        void* /*userData*/) {
    const char* tag = "INFO";
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)        tag = "ERROR";
    else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) tag = "WARN";
    else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT) return VK_FALSE;

    std::fprintf(stderr, "[mgfx::vk %s] %s\n", tag,
                 (data && data->pMessage) ? data->pMessage : "(no message)");
    return VK_FALSE;  // never abort the offending call
}

bool layerPresent(const char* name) {
    std::uint32_t count = 0;
    vkEnumerateInstanceLayerProperties(&count, nullptr);
    std::vector<VkLayerProperties> layers(count);
    vkEnumerateInstanceLayerProperties(&count, layers.data());
    for (auto& l : layers) {
        if (std::strcmp(l.layerName, name) == 0) return true;
    }
    return false;
}

bool instanceExtensionPresent(const char* name) {
    std::uint32_t count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> exts(count);
    vkEnumerateInstanceExtensionProperties(nullptr, &count, exts.data());
    for (auto& e : exts) {
        if (std::strcmp(e.extensionName, name) == 0) return true;
    }
    return false;
}

void appendUniqueExtension(std::vector<const char*>& extensions, const char* name) {
    if (!name) return;
    for (const char* existing : extensions) {
        if (existing && std::strcmp(existing, name) == 0) return;
    }
    extensions.push_back(name);
}

void appendUniqueExtensions(std::vector<const char*>& extensions,
                            const std::vector<const char*>& extra) {
    for (const char* name : extra) appendUniqueExtension(extensions, name);
}

struct SurfaceMaintenanceSupport {
    bool khr = false;
    bool ext = false;
};

SurfaceMaintenanceSupport appendOptionalSurfaceMaintenanceExtensions(
        std::vector<const char*>& extensions) {
    SurfaceMaintenanceSupport support{};
#if defined(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME)
    if (!instanceExtensionPresent(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME)) {
        return support;
    }
#else
    return support;
#endif

#if defined(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME) && \
    defined(VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME)
    if (instanceExtensionPresent(VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME)) {
        appendUniqueExtension(extensions, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
        appendUniqueExtension(extensions, VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME);
        support.khr = true;
    }
#endif
#if defined(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME) && \
    defined(VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME)
    if (instanceExtensionPresent(VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME)) {
        appendUniqueExtension(extensions, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
        appendUniqueExtension(extensions, VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME);
        support.ext = true;
    }
#endif
    return support;
}

VkDebugUtilsMessengerCreateInfoEXT defaultMessengerInfo() {
    VkDebugUtilsMessengerCreateInfoEXT i{};
    i.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    i.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT
                      | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    i.messageType     = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT
                      | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT
                      | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    i.pfnUserCallback = &debugCallback;
    return i;
}

}  // namespace

// ─── Instance ─────────────────────────────────────────────────────────────
Instance::Instance(const CreateInfo& info) {
    // App info — we promise Vulkan 1.3 minimum.
    VkApplicationInfo app{};
    app.sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName   = info.appName;
    app.applicationVersion = info.appVersion;
    app.pEngineName        = mgfx::version::label;
    app.engineVersion      = mgfx::version::packed;
    app.apiVersion         = VK_API_VERSION_1_3;

    // Layers — only validation if requested *and* present.
    std::vector<const char*> layers;
    bool wantValidation = info.enableValidation;
    if (wantValidation) {
        const char* kKhronos = "VK_LAYER_KHRONOS_validation";
        if (layerPresent(kKhronos)) {
            layers.push_back(kKhronos);
        } else {
            std::fprintf(stderr,
                "[mgfx::vk] validation requested but VK_LAYER_KHRONOS_validation "
                "not installed — proceeding without\n");
            wantValidation = false;
        }
    }

    // Extensions — caller's required (e.g. VK_KHR_surface + platform) plus
    // VK_EXT_debug_utils when validation is on.
    std::vector<const char*> extensions = info.extraExtensions;
    if (wantValidation && instanceExtensionPresent(VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
        appendUniqueExtension(extensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    } else {
        wantValidation = false;
    }

    VkInstanceCreateInfo ici{};
    ici.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo        = &app;
    ici.enabledLayerCount       = static_cast<std::uint32_t>(layers.size());
    ici.ppEnabledLayerNames     = layers.data();
    ici.enabledExtensionCount   = static_cast<std::uint32_t>(extensions.size());
    ici.ppEnabledExtensionNames = extensions.data();

    // Pre-instance debug messenger (catches errors during create/destroy).
    auto messengerInfo = defaultMessengerInfo();
    if (wantValidation) {
        ici.pNext = &messengerInfo;
    }

    const VkResult createResult = info.createInstance
        ? info.createInstance(ici, m_instance)
        : vkCreateInstance(&ici, nullptr, &m_instance);
    if (createResult != VK_SUCCESS) {
        throwVk("Vulkan instance creation", createResult, __FILE__, __LINE__);
    }
#ifdef ANDROID
    setAndroidShimInstance(m_instance);
#endif

    if (wantValidation) {
        auto vkCreateDebugUtilsMessengerEXT =
            reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(m_instance, "vkCreateDebugUtilsMessengerEXT"));
        if (vkCreateDebugUtilsMessengerEXT) {
            VK_CHECK(vkCreateDebugUtilsMessengerEXT(m_instance, &messengerInfo,
                                                    nullptr, &m_debugMessenger));
        }
    }
}

Instance::~Instance() {
    if (m_debugMessenger) {
        auto vkDestroyDebugUtilsMessengerEXT =
            reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(m_instance, "vkDestroyDebugUtilsMessengerEXT"));
        if (vkDestroyDebugUtilsMessengerEXT) {
            vkDestroyDebugUtilsMessengerEXT(m_instance, m_debugMessenger, nullptr);
        }
        m_debugMessenger = VK_NULL_HANDLE;
    }
    if (m_instance) {
        vkDestroyInstance(m_instance, nullptr);
        m_instance = VK_NULL_HANDLE;
    }
}

// ─── Surface ──────────────────────────────────────────────────────────────
Surface::Surface(VkInstance instance, VkSurfaceKHR surface)
    : m_instance(instance), m_surface(surface) {}

Surface::~Surface() {
    if (m_surface) {
        vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
        m_surface = VK_NULL_HANDLE;
    }
}

// ─── Device pick + logical creation ───────────────────────────────────────
namespace {

QueueFamilyIndices findQueueFamilies(
    VkPhysicalDevice phys, VkSurfaceKHR surface, bool requirePresent) {
    QueueFamilyIndices q{};
    std::uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(phys, &count, nullptr);
    std::vector<VkQueueFamilyProperties> fams(count);
    vkGetPhysicalDeviceQueueFamilyProperties(phys, &count, fams.data());
    for (std::uint32_t i = 0; i < count; ++i) {
        if (q.graphics == UINT32_MAX &&
            (fams[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
            q.graphics = i;
        }
        if (requirePresent && q.present == UINT32_MAX) {
            VkBool32 canPresent = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(phys, i, surface, &canPresent);
            if (canPresent) q.present = i;
        }
        if (q.transfer == UINT32_MAX && (fams[i].queueFlags & VK_QUEUE_TRANSFER_BIT) && !(fams[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
            q.transfer = i; // Prefer dedicated transfer queue
        }
        if (q.complete(requirePresent)) break;
    }
    // Fallback if no dedicated transfer queue is found
    if (q.transfer == UINT32_MAX) {
        for (std::uint32_t i = 0; i < count; ++i) {
            if (fams[i].queueFlags & VK_QUEUE_TRANSFER_BIT) {
                q.transfer = i;
                break;
            }
        }
    }
    return q;
}

std::vector<VkExtensionProperties> enumerateDeviceExtensions(VkPhysicalDevice phys) {
    constexpr std::uint32_t maxExtensions = 4096;
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        std::uint32_t count = 0;
        VK_CHECK(vkEnumerateDeviceExtensionProperties(phys, nullptr, &count, nullptr));
        if (count > maxExtensions)
            throw std::runtime_error("mgfx::vk::Device: extension inventory exceeds bound");
        std::vector<VkExtensionProperties> extensions(count);
        if (count == 0) return extensions;
        const auto capacity = count;
        const auto result = vkEnumerateDeviceExtensionProperties(
            phys, nullptr, &count, extensions.data());
        if (result == VK_INCOMPLETE) continue;
        VK_CHECK(result);
        if (count > capacity)
            throw std::runtime_error("mgfx::vk::Device: invalid extension inventory count");
        extensions.resize(count);
        return extensions;
    }
    throw std::runtime_error("mgfx::vk::Device: extension inventory did not stabilize");
}

bool extensionPresent(const std::vector<VkExtensionProperties>& extensions, const char* name) {
    for (const auto& extension : extensions)
        if (std::strcmp(extension.extensionName, name) == 0) return true;
    return false;
}

bool deviceExtensionPresent(VkPhysicalDevice phys, const char* name) {
    return extensionPresent(enumerateDeviceExtensions(phys), name);
}

constexpr const char* kRequiredBackendFeatures =
    "dynamic rendering + sync2 + timeline semaphore + descriptor indexing "
    "+ buffer device address + scalar block layout + shader demote to helper invocation "
    "+ independent blend + graphics queue + transfer queue";
constexpr const char* kRequiredSurfacePresentationFeatures =
    " + swapchain + present queue";

void queryBackendFeatureSupport(VkPhysicalDevice phys,
                                VkPhysicalDeviceFeatures& core,
                                VkPhysicalDeviceVulkan12Features& f12,
                                VkPhysicalDeviceVulkan13Features& f13) {
    f12 = {};
    f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;

    f13 = {};
    f13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    f13.pNext = &f12;

    VkPhysicalDeviceFeatures2 f2{};
    f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    f2.pNext = &f13;
    vkGetPhysicalDeviceFeatures2(phys, &f2);
    core = f2.features;
}

bool hasRequiredBackendFeatures(const VkPhysicalDeviceFeatures& core,
                                const VkPhysicalDeviceVulkan12Features& f12,
                                const VkPhysicalDeviceVulkan13Features& f13) {
    return core.independentBlend
        && f13.dynamicRendering
        && f13.synchronization2
        && f13.shaderDemoteToHelperInvocation
        && f12.timelineSemaphore
        && f12.descriptorIndexing
        && f12.bufferDeviceAddress
        && f12.scalarBlockLayout;
}

// Score a candidate; higher = better. Returns 0 if disqualified.
int scoreDevice(
    VkPhysicalDevice phys, VkSurfaceKHR surface, bool requirePresent) {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(phys, &props);

    if (props.apiVersion < VK_API_VERSION_1_3) return 0;
    if (!findQueueFamilies(phys, surface, requirePresent).complete(requirePresent)) return 0;
    if (requirePresent && !deviceExtensionPresent(phys, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) return 0;

    // Query the documented backend contract before accepting a device.
    VkPhysicalDeviceFeatures core{};
    VkPhysicalDeviceVulkan13Features f13{};
    VkPhysicalDeviceVulkan12Features f12{};
    queryBackendFeatureSupport(phys, core, f12, f13);
    if (!hasRequiredBackendFeatures(core, f12, f13)) return 0;

    int score = 1;
    if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)   score += 1000;
    else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score += 100;
    return score;
}

}  // namespace

Device::Device(VkInstance instance, VkSurfaceKHR surface,
               VkPhysicalDevice forcePhysicalDevice,
               bool requirePresent,
               bool khrSurfaceMaintenance1Enabled,
               bool extSurfaceMaintenance1Enabled,
               CreateDeviceFn createDevice,
               FragmentDensityDeviceRequest fragmentDensityRequest,
               const PhysicalDeviceUuid* forcePhysicalDeviceUuid,
               bool requestRayQuery) {
    if (!validFragmentDensityRequest(fragmentDensityRequest)) {
        throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::InvalidRequest,
            "mgfx::vk::Device: invalid density feature request");
    }
    if (requirePresent && surface == VK_NULL_HANDLE) {
        throw std::invalid_argument(
            "mgfx::vk::Device surface-backed presentation requires VkSurfaceKHR");
    }

    std::uint32_t count = 0;
    VK_CHECK(vkEnumeratePhysicalDevices(instance, &count, nullptr));
    if (count == 0) {
        throw std::runtime_error("vkEnumeratePhysicalDevices found 0 devices");
    }
    std::vector<VkPhysicalDevice> physicalDevices(count);
    vkEnumeratePhysicalDevices(instance, &count, physicalDevices.data());

    if (forcePhysicalDevice != VK_NULL_HANDLE) {
        m_physical = forcePhysicalDevice;
        // Verify the forced device supports the requirements
        if (scoreDevice(m_physical, surface, requirePresent) == 0) {
            throw std::runtime_error(
                std::string("mgfx::vk::Device forced physical device does not meet Vulkan 1.3 requirements: ") +
                kRequiredBackendFeatures + (requirePresent ? kRequiredSurfacePresentationFeatures : ""));
        }
        if (forcePhysicalDeviceUuid
            && queryPhysicalDeviceUuid(m_physical) != *forcePhysicalDeviceUuid) {
            throw std::runtime_error(
                "mgfx::vk::Device forced physical device does not match requested device UUID");
        }
    } else if (forcePhysicalDeviceUuid) {
        for (const auto& dev : physicalDevices) {
            if (queryPhysicalDeviceUuid(dev) != *forcePhysicalDeviceUuid) continue;
            if (scoreDevice(dev, surface, requirePresent) == 0) {
                throw std::runtime_error(
                    std::string("mgfx::vk::Device UUID-selected physical device no longer meets Vulkan 1.3 requirements: ") +
                    kRequiredBackendFeatures + (requirePresent ? kRequiredSurfacePresentationFeatures : ""));
            }
            m_physical = dev;
            break;
        }
        if (m_physical == VK_NULL_HANDLE) {
            throw std::runtime_error(
                "mgfx::vk::Device could not find the requested physical-device UUID");
        }
    } else {
        int bestScore = 0;
        for (const auto& dev : physicalDevices) {
            int s = scoreDevice(dev, surface, requirePresent);
            if (s > bestScore) {
                bestScore = s;
                m_physical = dev;
            }
        }
    }

    if (m_physical == VK_NULL_HANDLE) {
        throw std::runtime_error(
            std::string("no Vulkan 1.3 device with ") + kRequiredBackendFeatures +
            (requirePresent ? kRequiredSurfacePresentationFeatures : ""));
    }
    m_queueFamilies = findQueueFamilies(m_physical, surface, requirePresent);
    VkPhysicalDeviceDepthStencilResolveProperties depthResolve{};
    depthResolve.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES;
    VkPhysicalDeviceProperties2 physicalProperties{};
    physicalProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    physicalProperties.pNext = &depthResolve;
    vkGetPhysicalDeviceProperties2(m_physical, &physicalProperties);
    m_properties = physicalProperties.properties;
    m_conservativeDepthResolve =
        (depthResolve.supportedDepthResolveModes & VK_RESOLVE_MODE_MAX_BIT) != 0;
    m_nearestDepthResolve =
        (depthResolve.supportedDepthResolveModes & VK_RESOLVE_MODE_MIN_BIT) != 0;
    vkGetPhysicalDeviceMemoryProperties(m_physical, &m_memoryProps);
    m_deviceName = m_properties.deviceName;

    std::fprintf(stderr, "[mgfx::vk] picked GPU: %s (Vk %u.%u.%u)\n",
                 m_deviceName.c_str(),
                 VK_VERSION_MAJOR(m_properties.apiVersion),
                 VK_VERSION_MINOR(m_properties.apiVersion),
                 VK_VERSION_PATCH(m_properties.apiVersion));

    // Build queue-create infos. Most GPUs use one family for both graphics
    // and present; a few need two. We deduplicate via a set.
    std::set<std::uint32_t> uniqFamilies = {
        m_queueFamilies.graphics, m_queueFamilies.transfer
    };
    if (requirePresent) uniqFamilies.insert(m_queueFamilies.present);
    float prio = 1.0f;
    std::vector<VkDeviceQueueCreateInfo> qcis;
    for (auto fam : uniqFamilies) {
        VkDeviceQueueCreateInfo qci{};
        qci.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = fam;
        qci.queueCount       = 1;
        qci.pQueuePriorities = &prio;
        qcis.push_back(qci);
    }

    // One complete inventory for every optional capability of the selected
    // device. Native enumeration failure must not masquerade as known absence.
    const auto deviceExtensions = enumerateDeviceExtensions(m_physical);
    const auto hasDeviceExtension = [&](const char* name) {
        return extensionPresent(deviceExtensions, name);
    };

    // Query supported features so we can opt into the optional ones (i.e.
    // samplerAnisotropy) only when the device exposes them. The required
    // 1.3 features were already checked in `scoreDevice`.
    VkPhysicalDeviceFragmentShadingRateFeaturesKHR supportedFsrFeatures{};
    supportedFsrFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR;

    const bool hasFragmentShadingRateExtension =
        hasDeviceExtension(VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME);

    auto& density = m_fragmentDensityMapCapabilities;
    density.extension = hasDeviceExtension(VK_EXT_FRAGMENT_DENSITY_MAP_EXTENSION_NAME);
    density.extension2 = hasDeviceExtension(VK_EXT_FRAGMENT_DENSITY_MAP_2_EXTENSION_NAME);
    VkPhysicalDeviceFragmentDensityMapFeaturesEXT supportedDensity{};
    supportedDensity.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_DENSITY_MAP_FEATURES_EXT;
    VkPhysicalDeviceFragmentDensityMap2FeaturesEXT supportedDensity2{};
    supportedDensity2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_DENSITY_MAP_2_FEATURES_EXT;

    bool hasKhrSwapchainMaintenance1 = false;
    bool hasExtSwapchainMaintenance1 = false;
#if defined(VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)
    hasKhrSwapchainMaintenance1 = requirePresent && khrSurfaceMaintenance1Enabled &&
        hasDeviceExtension(VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
    VkPhysicalDeviceSwapchainMaintenance1FeaturesKHR supportedSwapchainMaintenanceKhr{};
    supportedSwapchainMaintenanceKhr.sType =
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_KHR;
#endif
#if defined(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)
    // KHR and EXT expose the same feature. Prefer the ratified KHR path and
    // query only one alias in the feature chain.
    hasExtSwapchainMaintenance1 = requirePresent && !hasKhrSwapchainMaintenance1 &&
        extSurfaceMaintenance1Enabled &&
        hasDeviceExtension(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT supportedSwapchainMaintenanceExt{};
    supportedSwapchainMaintenanceExt.sType =
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT;
#endif

    const bool rayQueryExtension = hasDeviceExtension(VK_KHR_RAY_QUERY_EXTENSION_NAME);
    const bool accelerationExtension = hasDeviceExtension(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
    const bool deferredHostExtension = hasDeviceExtension(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
    const bool rayExtensions = rayQueryExtension && accelerationExtension && deferredHostExtension;
    VkPhysicalDeviceRayQueryFeaturesKHR supportedRay{};
    supportedRay.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
    VkPhysicalDeviceAccelerationStructureFeaturesKHR supportedAcceleration{};
    supportedAcceleration.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;

    VkPhysicalDeviceVulkan11Features supported11{};
    supported11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    VkPhysicalDeviceVulkan12Features supported12{};
    supported12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;

    VkPhysicalDeviceFeatures2 supported2{};
    supported2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    void* supportedFeatureChain = nullptr;
    supported11.pNext = supportedFeatureChain;
    supported12.pNext = &supported11;
    supportedFeatureChain = &supported12;
    if (density.extension) {
        supportedDensity.pNext = supportedFeatureChain;
        supportedFeatureChain = &supportedDensity;
        if (density.extension2) {
            supportedDensity2.pNext = supportedFeatureChain;
            supportedFeatureChain = &supportedDensity2;
        }
    }
    if (hasFragmentShadingRateExtension) {
        supportedFsrFeatures.pNext = supportedFeatureChain;
        supportedFeatureChain = &supportedFsrFeatures;
    }
#if defined(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)
    if (hasExtSwapchainMaintenance1) {
        supportedSwapchainMaintenanceExt.pNext = supportedFeatureChain;
        supportedFeatureChain = &supportedSwapchainMaintenanceExt;
    }
#endif
#if defined(VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)
    if (hasKhrSwapchainMaintenance1) {
        supportedSwapchainMaintenanceKhr.pNext = supportedFeatureChain;
        supportedFeatureChain = &supportedSwapchainMaintenanceKhr;
    }
#endif
    if (rayExtensions) {
        supportedAcceleration.pNext = supportedFeatureChain;
        supportedRay.pNext = &supportedAcceleration;
        supportedFeatureChain = &supportedRay;
    }
    supported2.pNext = supportedFeatureChain;
    vkGetPhysicalDeviceFeatures2(m_physical, &supported2);
    m_rayQuerySupported = rayExtensions && supportedRay.rayQuery == VK_TRUE &&
        supportedAcceleration.accelerationStructure == VK_TRUE;
    m_rayQueryEnabled = requestRayQuery && m_rayQuerySupported;
    if (!requestRayQuery) m_rayQueryStatusReason = "not requested";
    else if (!rayQueryExtension) m_rayQueryStatusReason = "VK_KHR_ray_query unavailable";
    else if (!accelerationExtension) m_rayQueryStatusReason = "VK_KHR_acceleration_structure unavailable";
    else if (!deferredHostExtension) m_rayQueryStatusReason = "VK_KHR_deferred_host_operations unavailable";
    else if (supportedRay.rayQuery != VK_TRUE) m_rayQueryStatusReason = "rayQuery feature unavailable";
    else if (supportedAcceleration.accelerationStructure != VK_TRUE)
        m_rayQueryStatusReason = "accelerationStructure feature unavailable";
    else m_rayQueryStatusReason = "enabled: ray query and device acceleration-structure builds";
    m_samplerAnisotropy = (supported2.features.samplerAnisotropy == VK_TRUE);
    m_shaderClipDistance = (supported2.features.shaderClipDistance == VK_TRUE);
    m_multiDrawIndirect = (supported2.features.multiDrawIndirect == VK_TRUE);
    m_drawIndirectFirstInstance = (supported2.features.drawIndirectFirstInstance == VK_TRUE);
    m_textureCompressionAstcLdr = (supported2.features.textureCompressionASTC_LDR == VK_TRUE);
    m_textureCompressionEtc2 = (supported2.features.textureCompressionETC2 == VK_TRUE);
    m_textureCompressionBc = (supported2.features.textureCompressionBC == VK_TRUE);
    m_shaderFloat16 = (supported12.shaderFloat16 == VK_TRUE);
    m_separateDepthStencilLayouts = (supported12.separateDepthStencilLayouts == VK_TRUE);
    m_multiview = (supported11.multiview == VK_TRUE);

    density.fragmentDensityMap = supportedDensity.fragmentDensityMap == VK_TRUE;
    density.dynamic = supportedDensity.fragmentDensityMapDynamic == VK_TRUE;
    density.nonSubsampledImages = supportedDensity.fragmentDensityMapNonSubsampledImages == VK_TRUE;
    density.deferred = supportedDensity2.fragmentDensityMapDeferred == VK_TRUE;
    if (density.extension) {
        VkPhysicalDeviceFragmentDensityMapPropertiesEXT properties{};
        properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_DENSITY_MAP_PROPERTIES_EXT;
        VkPhysicalDeviceFragmentDensityMap2PropertiesEXT properties2{};
        properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_DENSITY_MAP_2_PROPERTIES_EXT;
        if (density.extension2) properties.pNext = &properties2;
        VkPhysicalDeviceProperties2 physicalProperties{};
        physicalProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        physicalProperties.pNext = &properties;
        vkGetPhysicalDeviceProperties2(m_physical, &physicalProperties);
        density.minTexelSize = properties.minFragmentDensityTexelSize;
        density.maxTexelSize = properties.maxFragmentDensityTexelSize;
        density.additionalInvocations = properties.fragmentDensityInvocations == VK_TRUE;
        density.subsampledLoads = properties2.subsampledLoads == VK_TRUE;
        density.coarseReconstructionEarlyAccess = properties2.subsampledCoarseReconstructionEarlyAccess == VK_TRUE;
        density.maxSubsampledArrayLayers = properties2.maxSubsampledArrayLayers;
        density.maxSubsampledSamplers = properties2.maxDescriptorSetSubsampledSamplers;
        if (density.fragmentDensityMap) {
            VkFormatProperties formatProperties{};
            vkGetPhysicalDeviceFormatProperties(m_physical, VK_FORMAT_R8G8_UNORM, &formatProperties);
            density.mapOptimalTilingFeatures = formatProperties.optimalTilingFeatures;
            VkImageFormatProperties imageProperties{};
            density.mapImageQueryResult = vkGetPhysicalDeviceImageFormatProperties(
                m_physical, VK_FORMAT_R8G8_UNORM, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_FRAGMENT_DENSITY_MAP_BIT_EXT, 0, &imageProperties);
            if (density.mapImageQueryResult == VK_SUCCESS) {
                density.maxMapImageExtent = {imageProperties.maxExtent.width, imageProperties.maxExtent.height};
                density.maxMapImageArrayLayers = imageProperties.maxArrayLayers;
                density.mapImageSampleCounts = imageProperties.sampleCounts;
            }
        }
    }
    density.queried = true;
    std::fprintf(stderr,
        "[mgfx::vk] density-map advertisement: extension=%d base=%d non-subsampled=%d "
        "dynamic=%d deferred=%d map-query=%d; physical advertisement only\n",
        int(density.extension), int(density.fragmentDensityMap), int(density.nonSubsampledImages),
        int(density.dynamic), int(density.deferred), int(density.mapImageQueryResult));

#if defined(VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)
    if (hasKhrSwapchainMaintenance1 &&
        supportedSwapchainMaintenanceKhr.swapchainMaintenance1 == VK_TRUE) {
        m_swapchainMaintenanceApi = SwapchainMaintenanceApi::Khr;
    }
#endif
#if defined(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)
    if (m_swapchainMaintenanceApi == SwapchainMaintenanceApi::None &&
        hasExtSwapchainMaintenance1 &&
        supportedSwapchainMaintenanceExt.swapchainMaintenance1 == VK_TRUE) {
        m_swapchainMaintenanceApi = SwapchainMaintenanceApi::Ext;
    }
#endif

    // The active VRS implementation creates a shading-rate *attachment* and
    // binds it during rasterization. Pipeline-only rate support cannot run
    // that path, so it is deliberately not treated as VRS capability.
    const auto densityResolution = resolveFragmentDensityDevicePlan(
        fragmentDensityRequest, density,
        hasFragmentShadingRateExtension && supportedFsrFeatures.attachmentFragmentShadingRate == VK_TRUE);
    if (!densityResolution.available()) {
        throw FragmentDensityUnavailable(densityResolution.unavailable,
            "mgfx::vk::Device: requested density creation contract unavailable");
    }
    const auto& densityPlan = densityResolution.plan;

    // Required backend features. Keep this enable chain in lockstep with
    // scoreDevice() so accepted devices and created devices share one
    // explicit contract.
    VkPhysicalDeviceVulkan11Features f11{};
    f11.sType     = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    f11.multiview = m_multiview ? VK_TRUE : VK_FALSE;

    VkPhysicalDeviceVulkan12Features f12{};
    f12.sType               = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    f12.timelineSemaphore   = VK_TRUE;
    f12.descriptorIndexing  = VK_TRUE;
    f12.bufferDeviceAddress = VK_TRUE;
    f12.scalarBlockLayout   = VK_TRUE;
    f12.shaderFloat16       = m_shaderFloat16 ? VK_TRUE : VK_FALSE;
    f12.separateDepthStencilLayouts =
        m_separateDepthStencilLayouts ? VK_TRUE : VK_FALSE;

    VkPhysicalDeviceVulkan13Features f13{};
    f13.sType             = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    f13.pNext             = &f12;
    f13.dynamicRendering  = VK_TRUE;
    f13.synchronization2  = VK_TRUE;
    f13.shaderDemoteToHelperInvocation = VK_TRUE;

    VkPhysicalDeviceFeatures2 f2{};
    f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    f2.pNext = &f13;
    // Phase 3.6 — independentBlend lets a multi-attachment pipeline have
    // per-attachment blend state. Used by the translucent mesh pipeline
    // (G-buffer aware): attachment 0 (HDR) does SRC_ALPHA blending,
    // attachment 1 (normal G-buffer) is mask-only (colorWriteMask = 0).
    // This core feature is required by scoreDevice() before selection.
    f2.features.independentBlend = VK_TRUE;
    // Material textures request tier-bounded anisotropy in Engine_Scene;
    // the matching device feature MUST be enabled here or sampler
    // creation fails Vulkan validation. We only enable it when the
    // device actually supports it — `Device::supportsAnisotropy()`
    // is the gate Engine_Scene reads.
    f2.features.samplerAnisotropy = m_samplerAnisotropy ? VK_TRUE : VK_FALSE;
    f2.features.shaderClipDistance = m_shaderClipDistance ? VK_TRUE : VK_FALSE;
    // Optional optimization capability. Enabling it only when supported lets
    // MeshPass legally issue bounded multi-draw indirect packets while devices
    // without the feature retain the existing one-command replay path.
    f2.features.multiDrawIndirect = m_multiDrawIndirect ? VK_TRUE : VK_FALSE;
    f2.features.drawIndirectFirstInstance = m_drawIndirectFirstInstance ? VK_TRUE : VK_FALSE;
    f2.features.textureCompressionASTC_LDR = m_textureCompressionAstcLdr ? VK_TRUE : VK_FALSE;
    f2.features.textureCompressionETC2 = m_textureCompressionEtc2 ? VK_TRUE : VK_FALSE;
    f2.features.textureCompressionBC = m_textureCompressionBc ? VK_TRUE : VK_FALSE;

    std::vector<const char*> deviceExts;
    if (requirePresent) {
        deviceExts.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }
#if defined(VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)
    if (m_swapchainMaintenanceApi == SwapchainMaintenanceApi::Khr) {
        deviceExts.push_back(VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
    }
#endif
#if defined(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)
    if (m_swapchainMaintenanceApi == SwapchainMaintenanceApi::Ext) {
        deviceExts.push_back(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
    }
#endif
    if (densityPlan.attachmentShadingRate) {
        deviceExts.push_back(VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME);
    }
    if (densityPlan.fragmentDensityMap) {
        deviceExts.push_back(VK_EXT_FRAGMENT_DENSITY_MAP_EXTENSION_NAME);
        if (densityPlan.deferredMapViews) {
            deviceExts.push_back(VK_EXT_FRAGMENT_DENSITY_MAP_2_EXTENSION_NAME);
        }
    }
    
    // Optional extension feature chain. Storage remains alive through
    // vkCreateDevice and only advertised features are enabled.
    void* enabledFeatureChain = nullptr;
    VkPhysicalDeviceFragmentShadingRateFeaturesKHR enabledFsrFeatures{};
    enabledFsrFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR;
    enabledFsrFeatures.pipelineFragmentShadingRate = VK_FALSE;
    enabledFsrFeatures.attachmentFragmentShadingRate = densityPlan.attachmentShadingRate ? VK_TRUE : VK_FALSE;
    
    if (densityPlan.attachmentShadingRate) {
        enabledFsrFeatures.pNext = enabledFeatureChain;
        enabledFeatureChain = &enabledFsrFeatures;
    }
    // Vulkan forbids enabling density maps with any KHR shading-rate feature.
    // Fresh enable structures are intentionally distinct from physical queries.
    VkPhysicalDeviceFragmentDensityMapFeaturesEXT enabledDensity{};
    enabledDensity.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_DENSITY_MAP_FEATURES_EXT;
    VkPhysicalDeviceFragmentDensityMap2FeaturesEXT enabledDensity2{};
    enabledDensity2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_DENSITY_MAP_2_FEATURES_EXT;
    if (densityPlan.fragmentDensityMap) {
        enabledDensity.fragmentDensityMap = VK_TRUE;
        enabledDensity.fragmentDensityMapDynamic = densityPlan.dynamicMapViews ? VK_TRUE : VK_FALSE;
        enabledDensity.fragmentDensityMapNonSubsampledImages = densityPlan.nonSubsampledImages ? VK_TRUE : VK_FALSE;
        if (densityPlan.deferredMapViews) {
            enabledDensity2.fragmentDensityMapDeferred = VK_TRUE;
            enabledDensity2.pNext = enabledFeatureChain;
            enabledFeatureChain = &enabledDensity2;
        }
        enabledDensity.pNext = enabledFeatureChain;
        enabledFeatureChain = &enabledDensity;
    }

#if defined(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)
    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT enabledSwapchainMaintenanceExt{};
    if (m_swapchainMaintenanceApi == SwapchainMaintenanceApi::Ext) {
        enabledSwapchainMaintenanceExt.sType =
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT;
        enabledSwapchainMaintenanceExt.swapchainMaintenance1 = VK_TRUE;
        enabledSwapchainMaintenanceExt.pNext = enabledFeatureChain;
        enabledFeatureChain = &enabledSwapchainMaintenanceExt;
    }
#endif
#if defined(VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)
    VkPhysicalDeviceSwapchainMaintenance1FeaturesKHR enabledSwapchainMaintenanceKhr{};
    if (m_swapchainMaintenanceApi == SwapchainMaintenanceApi::Khr) {
        enabledSwapchainMaintenanceKhr.sType =
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_KHR;
        enabledSwapchainMaintenanceKhr.swapchainMaintenance1 = VK_TRUE;
        enabledSwapchainMaintenanceKhr.pNext = enabledFeatureChain;
        enabledFeatureChain = &enabledSwapchainMaintenanceKhr;
    }
#endif
    VkPhysicalDeviceRayQueryFeaturesKHR enabledRay{};
    enabledRay.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
    VkPhysicalDeviceAccelerationStructureFeaturesKHR enabledAcceleration{};
    enabledAcceleration.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    if (m_rayQueryEnabled) {
        deviceExts.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
        deviceExts.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
        deviceExts.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
        enabledAcceleration.accelerationStructure = VK_TRUE;
        enabledAcceleration.pNext = enabledFeatureChain;
        enabledRay.rayQuery = VK_TRUE;
        enabledRay.pNext = &enabledAcceleration;
        enabledFeatureChain = &enabledRay;
    }
    f11.pNext = enabledFeatureChain;
    f12.pNext = &f11;

    if (hasDeviceExtension(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME)) {
        deviceExts.push_back(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
        m_supportsExternalMemoryFd = true;
    } else {
        m_supportsExternalMemoryFd = false;
    }
    if (hasDeviceExtension(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME)) {
        deviceExts.push_back(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
        m_supportsExternalSemaphoreFd = true;
    } else {
        m_supportsExternalSemaphoreFd = false;
    }

    VkDeviceCreateInfo dci{};
    dci.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.pNext                   = &f2;
    dci.queueCreateInfoCount    = static_cast<std::uint32_t>(qcis.size());
    dci.pQueueCreateInfos       = qcis.data();
    dci.enabledExtensionCount   = static_cast<std::uint32_t>(deviceExts.size());
    dci.ppEnabledExtensionNames = deviceExts.data();
    // Layers on devices are deprecated since Vk 1.1; don't pass them.

    const VkResult createResult = createDevice
        ? createDevice(m_physical, dci, m_device)
        : vkCreateDevice(m_physical, &dci, nullptr, &m_device);
    if (createResult != VK_SUCCESS) {
        throwVk("Vulkan device creation", createResult, __FILE__, __LINE__);
    }
    m_fragmentDensityDevicePlan = densityPlan;
    m_supportsFragmentShadingRate = densityPlan.attachmentShadingRate;
    if (densityPlan.fragmentDensityMap) {
        std::fprintf(stderr,
            "[mgfx::vk] density device features enabled: dynamic=%d non-subsampled=%d deferred=%d; "
            "KHR shading rate disabled; render admission pending\n",
            int(densityPlan.dynamicMapViews), int(densityPlan.nonSubsampledImages),
            int(densityPlan.deferredMapViews));
    }

    vkGetDeviceQueue(m_device, m_queueFamilies.graphics, 0, &m_graphicsQueue);
    if (requirePresent) {
        vkGetDeviceQueue(m_device, m_queueFamilies.present, 0, &m_presentQueue);
    }
    vkGetDeviceQueue(m_device, m_queueFamilies.transfer, 0, &m_transferQueue);
}

Device::~Device() {
    if (m_device) {
        vkDestroyDevice(m_device, nullptr);
        m_device = VK_NULL_HANDLE;
    }
}

bool Device::supportsTextureFormat(
    VkFormat format,
    bool requireLinearFiltering) const noexcept {
    if (m_physical == VK_NULL_HANDLE || format == VK_FORMAT_UNDEFINED) return false;

    // Logical-device compression feature gates: Vulkan requires the matching
    // core compression feature to be enabled at vkCreateDevice time.
    switch (format) {
        case VK_FORMAT_ASTC_4x4_UNORM_BLOCK:
        case VK_FORMAT_ASTC_4x4_SRGB_BLOCK:
        case VK_FORMAT_ASTC_6x6_UNORM_BLOCK:
        case VK_FORMAT_ASTC_6x6_SRGB_BLOCK:
            if (!m_textureCompressionAstcLdr) return false;
            break;
        case VK_FORMAT_EAC_R11_UNORM_BLOCK:
        case VK_FORMAT_EAC_R11_SNORM_BLOCK:
        case VK_FORMAT_EAC_R11G11_UNORM_BLOCK:
        case VK_FORMAT_EAC_R11G11_SNORM_BLOCK:
        case VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK:
        case VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK:
        case VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK:
        case VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK:
            if (!m_textureCompressionEtc2) return false;
            break;
        case VK_FORMAT_BC5_UNORM_BLOCK:
        case VK_FORMAT_BC5_SNORM_BLOCK:
        case VK_FORMAT_BC7_UNORM_BLOCK:
        case VK_FORMAT_BC7_SRGB_BLOCK:
            if (!m_textureCompressionBc) return false;
            break;
        default:
            break;
    }

    VkFormatProperties formatProperties{};
    vkGetPhysicalDeviceFormatProperties(m_physical, format, &formatProperties);
    VkFormatFeatureFlags required =
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if (requireLinearFiltering) {
        required |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    }
    if ((formatProperties.optimalTilingFeatures & required) != required) {
        return false;
    }

    VkImageFormatProperties imageProperties{};
    const VkResult result = vkGetPhysicalDeviceImageFormatProperties(
        m_physical,
        format,
        VK_IMAGE_TYPE_2D,
        VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        0,
        &imageProperties);
    return result == VK_SUCCESS;
}

VkSampleCountFlags Device::attachmentSampleCounts(
    VkFormat format, VkImageUsageFlags usage, VkExtent2D extent, VkImageCreateFlags flags) const noexcept {
    // This owner admits only ordinary or explicitly subsampled 2D attachments.
    // The latter is physical support, not logical feature enablement or proof
    // that native resolve/output/capture images share a legal topology.
    if ((flags & ~static_cast<VkImageCreateFlags>(VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT)) != 0 ||
        (flags != 0 && (!m_fragmentDensityMapCapabilities.queried ||
                        !m_fragmentDensityMapCapabilities.fragmentDensityMap)))
        return 0;
    const VkImageUsageFlags attachmentUsage =
        usage & ~static_cast<VkImageUsageFlags>(VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT);
    const bool color = attachmentUsage == VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    const bool depth = attachmentUsage == VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if ((!color && !depth) || m_physical == VK_NULL_HANDLE ||
        format == VK_FORMAT_UNDEFINED || extent.width == 0 || extent.height == 0)
        return 0;
    const auto& limits = m_properties.limits;
    if (extent.width > limits.maxFramebufferWidth || extent.height > limits.maxFramebufferHeight ||
        extent.width > limits.maxImageDimension2D || extent.height > limits.maxImageDimension2D)
        return 0;

    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(m_physical, format, &properties);
    const VkFormatFeatureFlags required = color
        ? VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT
        : VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if ((properties.optimalTilingFeatures & required) != required) return 0;

    VkImageFormatProperties image{};
    if (vkGetPhysicalDeviceImageFormatProperties(m_physical, format, VK_IMAGE_TYPE_2D,
            VK_IMAGE_TILING_OPTIMAL, usage, flags, &image) != VK_SUCCESS ||
        extent.width > image.maxExtent.width || extent.height > image.maxExtent.height ||
        image.maxExtent.depth < 1 || image.maxMipLevels < 1 || image.maxArrayLayers < 1)
        return 0;
    VkSampleCountFlags samples = image.sampleCounts & (color ? limits.framebufferColorSampleCounts
                                                           : limits.framebufferDepthSampleCounts);
    if (depth && (format == VK_FORMAT_D16_UNORM_S8_UINT || format == VK_FORMAT_D24_UNORM_S8_UINT ||
                  format == VK_FORMAT_D32_SFLOAT_S8_UINT || format == VK_FORMAT_S8_UINT))
        samples &= limits.framebufferStencilSampleCounts;
    return samples;
}

VkSampleCountFlags Device::imageSampleCounts(
    VkFormat format, VkImageUsageFlags usage, VkExtent2D extent) const noexcept {
    constexpr VkImageUsageFlags supportedUsage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    const bool color = (usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0;
    const bool depth = (usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
    if (m_physical == VK_NULL_HANDLE || format == VK_FORMAT_UNDEFINED ||
        extent.width == 0 || extent.height == 0 || color == depth ||
        (usage & ~supportedUsage) != 0)
        return 0;

    const auto& limits = m_properties.limits;
    if (extent.width > limits.maxFramebufferWidth || extent.height > limits.maxFramebufferHeight ||
        extent.width > limits.maxImageDimension2D || extent.height > limits.maxImageDimension2D)
        return 0;

    VkFormatFeatureFlags required = color
        ? VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT
        : VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (usage & VK_IMAGE_USAGE_SAMPLED_BIT) required |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if (usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) required |= VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
    if (usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) required |= VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(m_physical, format, &properties);
    if ((properties.optimalTilingFeatures & required) != required) return 0;

    VkImageFormatProperties image{};
    if (vkGetPhysicalDeviceImageFormatProperties(m_physical, format, VK_IMAGE_TYPE_2D,
            VK_IMAGE_TILING_OPTIMAL, usage, 0, &image) != VK_SUCCESS ||
        extent.width > image.maxExtent.width || extent.height > image.maxExtent.height ||
        image.maxExtent.depth < 1 || image.maxMipLevels < 1 || image.maxArrayLayers < 1 ||
        image.maxResourceSize == 0)
        return 0;

    VkSampleCountFlags samples = image.sampleCounts & (color ? limits.framebufferColorSampleCounts
                                                           : limits.framebufferDepthSampleCounts);
    const bool stencil = depth && (format == VK_FORMAT_D16_UNORM_S8_UINT ||
        format == VK_FORMAT_D24_UNORM_S8_UINT || format == VK_FORMAT_D32_SFLOAT_S8_UINT ||
        format == VK_FORMAT_S8_UINT);
    if (stencil) samples &= limits.framebufferStencilSampleCounts;
    if (usage & VK_IMAGE_USAGE_SAMPLED_BIT) {
        samples &= color ? limits.sampledImageColorSampleCounts : limits.sampledImageDepthSampleCounts;
        if (stencil) samples &= limits.sampledImageStencilSampleCounts;
    }
    return samples;
}

bool Device::supportsOpaqueSceneCapture(
    VkFormat format, VkExtent2D sourceExtent, VkExtent2D captureExtent,
    std::uint32_t mipLevels, bool halfResolution,
    VkDeviceSize* maxCaptureResourceSize) const noexcept {
    if (maxCaptureResourceSize) *maxCaptureResourceSize = 0;
    if (m_physical == VK_NULL_HANDLE || format == VK_FORMAT_UNDEFINED ||
        sourceExtent.width == 0 || sourceExtent.height == 0 ||
        captureExtent.width == 0 || captureExtent.height == 0 || mipLevels == 0)
        return false;
    const VkExtent2D expected = halfResolution
        ? VkExtent2D{std::max(sourceExtent.width / 2, 1u), std::max(sourceExtent.height / 2, 1u)}
        : sourceExtent;
    if (captureExtent.width != expected.width || captureExtent.height != expected.height ||
        captureExtent.width > m_properties.limits.maxImageDimension2D ||
        captureExtent.height > m_properties.limits.maxImageDimension2D)
        return false;
    std::uint32_t maxMips = 1;
    for (auto dimension = std::max(captureExtent.width, captureExtent.height);
         dimension > 1; dimension /= 2) ++maxMips;
    if (mipLevels > maxMips ||
        !(imageSampleCounts(format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, sourceExtent) &
          VK_SAMPLE_COUNT_1_BIT)) return false;

    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(m_physical, format, &properties);
    // The capture sampler uses linear filtering even for a single-mip image.
    VkFormatFeatureFlags required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
        VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if (halfResolution || mipLevels > 1) {
        required |= VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
    }
    if ((properties.optimalTilingFeatures & required) != required) return false;

    VkImageFormatProperties image{};
    const auto usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                       VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (vkGetPhysicalDeviceImageFormatProperties(m_physical, format, VK_IMAGE_TYPE_2D,
            VK_IMAGE_TILING_OPTIMAL, usage, 0, &image) != VK_SUCCESS ||
        captureExtent.width > image.maxExtent.width || captureExtent.height > image.maxExtent.height ||
        image.maxExtent.depth < 1 || image.maxArrayLayers < 1 ||
        mipLevels > image.maxMipLevels || image.maxResourceSize == 0 ||
        !(image.sampleCounts & VK_SAMPLE_COUNT_1_BIT) ||
        !(m_properties.limits.sampledImageColorSampleCounts & VK_SAMPLE_COUNT_1_BIT))
        return false;
    if (maxCaptureResourceSize) *maxCaptureResourceSize = image.maxResourceSize;
    return true;
}

bool Device::supportsOpaqueDepthInterval(
    VkFormat depthFormat, VkExtent2D extent, VkDeviceSize* maxOutputResourceSize) const noexcept {
    if (maxOutputResourceSize) *maxOutputResourceSize = 0;
    if (depthFormat != VK_FORMAT_D32_SFLOAT ||
        !(imageSampleCounts(depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
            VK_IMAGE_USAGE_SAMPLED_BIT, extent) & VK_SAMPLE_COUNT_4_BIT)) return false;
    constexpr VkFormat format = VK_FORMAT_R32G32_SFLOAT;
    constexpr VkImageUsageFlags usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(m_physical, format, &properties);
    constexpr auto required = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if ((properties.optimalTilingFeatures & required) != required) return false;
    VkImageFormatProperties image{};
    if (vkGetPhysicalDeviceImageFormatProperties(m_physical, format, VK_IMAGE_TYPE_2D,
            VK_IMAGE_TILING_OPTIMAL, usage, 0, &image) != VK_SUCCESS ||
        extent.width > image.maxExtent.width || extent.height > image.maxExtent.height ||
        image.maxExtent.depth < 1 || image.maxMipLevels < 1 || image.maxArrayLayers < 1 ||
        image.maxResourceSize == 0 || !(image.sampleCounts & VK_SAMPLE_COUNT_1_BIT) ||
        !(m_properties.limits.sampledImageColorSampleCounts & VK_SAMPLE_COUNT_1_BIT) ||
        !(m_properties.limits.storageImageSampleCounts & VK_SAMPLE_COUNT_1_BIT)) return false;
    if (maxOutputResourceSize) *maxOutputResourceSize = image.maxResourceSize;
    return true;
}

bool Device::supportsCompositeTranslucentDepth(
    VkFormat depthFormat, VkExtent2D extent, VkDeviceSize* maxOutputResourceSize) const noexcept {
    if (maxOutputResourceSize) *maxOutputResourceSize = 0;
    if (!m_nearestDepthResolve || depthFormat != VK_FORMAT_D32_SFLOAT) return false;
    constexpr VkImageUsageFlags usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    const auto samples = imageSampleCounts(depthFormat, usage, extent);
    if ((samples & (VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_4_BIT)) !=
        (VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_4_BIT)) return false;
    VkImageFormatProperties image{};
    if (vkGetPhysicalDeviceImageFormatProperties(m_physical, depthFormat, VK_IMAGE_TYPE_2D,
            VK_IMAGE_TILING_OPTIMAL, usage, 0, &image) != VK_SUCCESS ||
        extent.width > image.maxExtent.width || extent.height > image.maxExtent.height ||
        image.maxExtent.depth < 1 || image.maxMipLevels < 1 || image.maxArrayLayers < 1 ||
        !(image.sampleCounts & VK_SAMPLE_COUNT_1_BIT) || image.maxResourceSize == 0) return false;
    if (maxOutputResourceSize) *maxOutputResourceSize = image.maxResourceSize;
    return true;
}

bool Device::supportsExternalImageFd(
    VkFormat format,
    VkImageType type,
    VkImageTiling tiling,
    VkImageUsageFlags usage,
    VkImageCreateFlags flags) const noexcept {
    if (!m_supportsExternalMemoryFd || m_physical == VK_NULL_HANDLE) return false;

    VkPhysicalDeviceExternalImageFormatInfo externalInfo{};
    externalInfo.sType =
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO;
    externalInfo.handleType =
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT_KHR;

    VkPhysicalDeviceImageFormatInfo2 formatInfo{};
    formatInfo.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2;
    formatInfo.pNext = &externalInfo;
    formatInfo.format = format;
    formatInfo.type = type;
    formatInfo.tiling = tiling;
    formatInfo.usage = usage;
    formatInfo.flags = flags;

    VkExternalImageFormatProperties externalProperties{};
    externalProperties.sType =
        VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES;

    VkImageFormatProperties2 properties{};
    properties.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2;
    properties.pNext = &externalProperties;

    if (vkGetPhysicalDeviceImageFormatProperties2(
            m_physical, &formatInfo, &properties) != VK_SUCCESS) {
        return false;
    }

    const auto& external = externalProperties.externalMemoryProperties;
    return (external.compatibleHandleTypes
                & VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT_KHR) != 0U
        && (external.externalMemoryFeatures
                & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT) != 0U;
}

VkResult Device::waitIdleChecked() const noexcept {
    const std::scoped_lock queueAccess(
        m_graphicsQueueMutex, m_transferQueueMutex, m_presentQueueMutex);
    return mgfx::vk::checkedDeviceWaitIdle(m_device, vkDeviceWaitIdle);
}

void Device::waitIdle() const {
    (void)waitIdleChecked();
}

// ─── Context aggregate ────────────────────────────────────────────────────
Context::Context(const CreateInfo& info)
    : m_memoryBudget(std::make_shared<DeviceMemoryBudgetState>(info.deviceMemoryBudgetBytes)),
      m_memoryReservation(info.memoryReservation),
      m_collectNativeUploadCounters(info.collectNativeUploadCounters) {
    m_shaderBinaryDirectory = info.shaderBinaryDirectory;
    m_pipelineCachePath = info.pipelineCachePath;
    if (!validXRDisplayRefreshRequest(info.xrDisplayRefreshRateHz) ||
        (info.xrDisplayRefreshRateHz != 0.0f && !info.enableXR))
        throw std::invalid_argument("mgfx::vk::Context: refresh request requires XR and must be 0, 72, 80, 90, or 120 Hz");
    if (!validFragmentDensityRequest(info.fragmentDensityRequest)) {
        throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::InvalidRequest,
            "mgfx::vk::Context: invalid density feature request");
    }
    const bool densityRequested =
        info.fragmentDensityRequest.backend == FragmentDensityBackend::FragmentDensityMap;
    if (info.xrFixedFoveation &&
        (!validXRFixedFoveationRequest(*info.xrFixedFoveation) ||
         !densityRequested || !info.fragmentDensityRequest.deferredMapViews || info.xrDiagnosticTest)) {
        throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::InvalidRequest,
            "mgfx::vk::Context: fixed profile requires explicit R8G8 contract, density/deferred intent "
            "and non-diagnostic transport; capture awaits complete render admission");
    }
    const bool requireNativeSurface =
        info.nativeSurfaceMode == NativeSurfaceMode::Required;
    if (densityRequested && (!info.enableXR || info.nativeSurfaceMode != NativeSurfaceMode::None)) {
        throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::XRRequired,
            "mgfx::vk::Context: density creation currently requires XR without native WSI");
    }
    if (info.requireXR && !info.enableXR) {
        throw std::invalid_argument("mgfx::vk::Context: required XR must be enabled");
    }
    const bool externalSurface = requireNativeSurface && static_cast<bool>(info.surfaceFactory);

    if (!requireNativeSurface && info.surfaceFactory) {
        throw std::invalid_argument(
            "mgfx::vk::Context no-surface mode cannot also own a surfaceFactory");
    }

    // Host callbacks are useful beyond WSI (for example Android lifecycle
    // event pumping), so retain them independently of native-surface policy.
    m_surfaceFactory         = requireNativeSurface ? info.surfaceFactory : decltype(m_surfaceFactory){};
    m_framebufferSizeProvider = info.framebufferSizeProvider;
    m_shouldCloseCallback     = info.shouldCloseCallback;
    m_pollEventsCallback      = info.pollEventsCallback;
    m_waitEventsCallback      = info.waitEventsCallback;
    m_consumeResizedCallback  = info.consumeResizedCallback;

    std::vector<const char*> extensions;

    if (info.enableXR) {
        XRContext::CreateInfo xrInfo;
        xrInfo.appName = info.appName;
        xrInfo.androidVm = info.androidVm;
        xrInfo.androidActivity = info.androidActivity;
        xrInfo.fragmentDensityBackend = info.fragmentDensityRequest.backend;
        xrInfo.required = info.requireXR;
        xrInfo.displayRefreshRateHz = info.xrDisplayRefreshRateHz;
        m_xrContext = std::make_unique<XRContext>(xrInfo);
        if (densityRequested && (!m_xrContext->isValid() ||
                                !m_xrContext->fixedFoveationEnablement().familyEnabled)) {
            throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::XRUnavailable,
                "mgfx::vk::Context: density requires successful XR family creation");
        }
        if (m_xrContext->isValid()) {
            // mGFX requests Vulkan 1.3. Check the XR minimum and report its
            // tested range; runtime-owned creation and Device feature checks
            // remain authoritative for whether this request actually works.
            m_xrContext->validateVulkanApiVersion(VK_API_VERSION_1_3);
        }
    }

    if (requireNativeSurface) {
        if (externalSurface) {
            if (!info.framebufferSizeProvider) {
                throw std::runtime_error(
                    "mgfx::vk::Context external surface requires framebufferSizeProvider");
            }
            appendUniqueExtensions(extensions, info.instanceExtensions);
        } else {
            m_window = std::make_unique<Window>(Window::CreateInfo{
                .width = info.width,
                .height = info.height,
                .title = info.title,
                .fullscreenWindowed = info.desktopFullscreenWindowed,
                .preferX11CurrentMode = info.preferX11CurrentMode,
                .visible = info.windowVisible,
            });
            appendUniqueExtensions(extensions, Window::requiredInstanceExtensions());
            appendUniqueExtensions(extensions, info.instanceExtensions);
        }
    } else {
        // OpenXR/headless Vulkan creation does not need VK_KHR_surface or a
        // platform surface extension. Explicit caller extensions remain legal
        // for other non-WSI capabilities.
        appendUniqueExtensions(extensions, info.instanceExtensions);
    }

    SurfaceMaintenanceSupport surfaceMaintenance{};
    if (requireNativeSurface) {
        surfaceMaintenance = appendOptionalSurfaceMaintenanceExtensions(extensions);
    }

    Instance::CreateInstanceFn createInstance;
    if (m_xrContext && m_xrContext->isValid()) {
        XRContext* xr = m_xrContext.get();
        createInstance = [xr](const VkInstanceCreateInfo& createInfo,
                              VkInstance& outInstance) {
            return xr->createVulkanInstance(createInfo, outInstance);
        };
    }

    m_instance = std::make_unique<Instance>(Instance::CreateInfo{
        .appName            = info.appName,
        .appVersion         = info.appVersion,
        .extraExtensions    = extensions,
        .enableValidation   = info.enableValidation,
        .createInstance     = std::move(createInstance),
    });

    if (requireNativeSurface) {
        VkSurfaceKHR rawSurface = createPlatformSurface();
        if (rawSurface == VK_NULL_HANDLE) {
            throw std::runtime_error("mgfx::vk::Context surfaceFactory returned VK_NULL_HANDLE");
        }
        m_surface = std::make_unique<Surface>(m_instance->handle(), rawSurface);
        m_surfaceGeneration = 1;
    }

    VkPhysicalDevice pd = info.forcePhysicalDevice;
    if ((densityRequested || pd == VK_NULL_HANDLE) && m_xrContext && m_xrContext->isValid()) {
        const auto runtimeDevice = m_xrContext->getVulkanPhysicalDevice(m_instance->handle());
        if (densityRequested && (runtimeDevice == VK_NULL_HANDLE ||
            (pd != VK_NULL_HANDLE && pd != runtimeDevice))) {
            throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::RuntimeGpuMismatch,
                "mgfx::vk::Context: density must use the runtime-selected Vulkan physical device");
        }
        pd = runtimeDevice;
    }

    Device::CreateDeviceFn createDevice;
    if (m_xrContext && m_xrContext->isValid()) {
        XRContext* xr = m_xrContext.get();
        createDevice = [xr](VkPhysicalDevice physicalDevice,
                            const VkDeviceCreateInfo& createInfo,
                            VkDevice& outDevice) {
            return xr->createVulkanDevice(physicalDevice, createInfo, outDevice);
        };
    }

    const PhysicalDeviceUuid* requiredUuid = info.forcePhysicalDeviceUuid
        ? &*info.forcePhysicalDeviceUuid : nullptr;
    m_device = std::make_unique<Device>(
        m_instance->handle(),
        m_surface ? m_surface->handle() : VK_NULL_HANDLE,
        pd,
        requireNativeSurface,
        surfaceMaintenance.khr,
        surfaceMaintenance.ext,
        std::move(createDevice),
        info.fragmentDensityRequest,
        requiredUuid,
        info.requestRayQuery);

    if (m_xrContext && m_xrContext->isValid()) {
        m_xrSwapchain = std::make_unique<XRSwapchain>(
            *m_xrContext, m_instance->handle(), *m_device);
        m_xrSwapchain->initialize(m_device->queueFamilies().graphics, 0,
                                 info.xrDiagnosticTest, info.xrEyeRenderScale,
                                 info.xrFixedEyeExtent, info.xrFixedFoveation, info.xrDiagnosticViewRecipe,
                                 info.xrDisplayRefreshRateHz);
    }

    const auto initialCache = loadValidatedPipelineCache(
        m_pipelineCachePath, m_device->properties());
    VkPipelineCacheCreateInfo cacheInfo{};
    cacheInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    cacheInfo.initialDataSize = initialCache.size();
    cacheInfo.pInitialData = initialCache.empty() ? nullptr : initialCache.data();
    if (vkCreatePipelineCache(m_device->logical(), &cacheInfo, nullptr, &m_pipelineCache) != VK_SUCCESS &&
        !initialCache.empty()) {
        cacheInfo.initialDataSize = 0;
        cacheInfo.pInitialData = nullptr;
        vkCreatePipelineCache(m_device->logical(), &cacheInfo, nullptr, &m_pipelineCache);
    }
}

Context::~Context() {
    // Shutdown order is part of the XR/Vulkan ownership contract. An XR-backed
    // VkInstance/VkDevice may be created through XR_KHR_vulkan_enable2, so the
    // OpenXR instance must outlive those Vulkan objects. Keep this explicit
    // instead of relying on member declaration order: future fields can move
    // without silently inverting cross-API lifetime dependencies.
    if (m_pipelineCache != VK_NULL_HANDLE && m_device) {
        savePipelineCacheAtomically(
            m_pipelineCachePath, m_device->logical(), m_pipelineCache, m_device->properties());
        vkDestroyPipelineCache(m_device->logical(), m_pipelineCache, nullptr);
        m_pipelineCache = VK_NULL_HANDLE;
    }

    // XrSession/swapchains reference the Vulkan device; retire them first.
    m_xrSwapchain.reset();
    // Vulkan objects created through the XR runtime must retire while the
    // XrInstance that authorized their creation is still alive.
    m_device.reset();
    m_surface.reset();
    m_instance.reset();
    m_xrContext.reset();
    m_window.reset();
}

VkResult Context::allocateMemory(const VkMemoryAllocateInfo* info,
    const VkAllocationCallbacks* callbacks, VkDeviceMemory* memory) const {
    if (!info || !memory || !m_device || !m_memoryBudget) return VK_ERROR_INITIALIZATION_FAILED;
    *memory = VK_NULL_HANDLE;
    auto lease = std::make_shared<DeviceMemoryLease>();
    lease->budget = m_memoryBudget;
    lease->bytes = info->allocationSize;
    if (m_memoryReservation) {
        const auto& properties = m_device->memoryProps();
        if (info->memoryTypeIndex >= properties.memoryTypeCount) return VK_ERROR_INITIALIZATION_FAILED;
        const bool local = (properties.memoryTypes[info->memoryTypeIndex].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0;
        lease->aggregateReservation = m_memoryReservation(local ? 0u : lease->bytes, local ? lease->bytes : 0u);
        if (!lease->aggregateReservation) throw DeviceMemoryBudgetExceeded();
    }
    {
        std::lock_guard lock(m_memoryBudget->mutex);
        if (m_memoryBudget->liveBytes > m_memoryBudget->limitBytes ||
            lease->bytes > m_memoryBudget->limitBytes - m_memoryBudget->liveBytes)
            throw DeviceMemoryBudgetExceeded();
        m_memoryBudget->liveBytes += lease->bytes;
        ++m_memoryBudget->liveAllocations;
        m_memoryBudget->peakBytes = std::max(m_memoryBudget->peakBytes, m_memoryBudget->liveBytes);
        lease->admitted = true;
    }
    VkDeviceMemory allocated = VK_NULL_HANDLE;
    const VkResult result = vkAllocateMemory(m_device->logical(), info, callbacks, &allocated);
    if (result != VK_SUCCESS) return result; // lease rolls back admission
    if (allocated == VK_NULL_HANDLE) return VK_ERROR_INITIALIZATION_FAILED;
    try {
        std::lock_guard lock(m_memoryBudget->mutex);
        if (!m_memoryBudget->allocations.emplace(allocated, lease).second)
            throw std::logic_error("duplicate live Vulkan memory handle");
    } catch (...) {
        vkFreeMemory(m_device->logical(), allocated, callbacks);
        throw;
    }
    *memory = allocated;
    return VK_SUCCESS;
}

void Context::freeMemory(VkDeviceMemory memory, const VkAllocationCallbacks* callbacks) const noexcept {
    if (!memory || !m_device) return;
    std::shared_ptr<DeviceMemoryLease> lease;
    if (m_memoryBudget) {
        std::lock_guard lock(m_memoryBudget->mutex);
        const auto it = m_memoryBudget->allocations.find(memory);
        if (it != m_memoryBudget->allocations.end()) {
            lease = std::move(it->second);
            m_memoryBudget->allocations.erase(it);
        }
    }
    vkFreeMemory(m_device->logical(), memory, callbacks);
    // Release accounting only after native memory is freed, without holding
    // the registry mutex while the lease destructor takes its own lock.
    lease.reset();
}

DeviceMemoryBudgetSnapshot Context::deviceMemoryBudgetSnapshot() const noexcept {
    if (!m_memoryBudget) return {};
    std::lock_guard lock(m_memoryBudget->mutex);
    return {m_memoryBudget->limitBytes, m_memoryBudget->liveBytes, m_memoryBudget->peakBytes,
            m_memoryBudget->liveAllocations};
}

namespace {
void saturatingUploadAdd(std::atomic<std::uint64_t>& counter, std::uint64_t bytes,
                         std::atomic<bool>& saturated) noexcept {
    auto old = counter.load(std::memory_order_relaxed);
    for (;;) {
        const auto max = std::numeric_limits<std::uint64_t>::max();
        const bool overflow = bytes > max - old;
        const auto next = overflow ? max : old + bytes;
        if (counter.compare_exchange_weak(old, next, std::memory_order_relaxed)) {
            if (overflow) saturated.store(true, std::memory_order_relaxed);
            return;
        }
    }
}
} // namespace

void Context::recordNativeUploadHostStaging(std::uint64_t bytes) const noexcept {
    if (m_collectNativeUploadCounters) saturatingUploadAdd(m_uploadHostBytes, bytes, m_uploadCounterSaturated);
}
void Context::recordNativeUploadHostDirectWrite(std::uint64_t bytes) const noexcept {
    if (m_collectNativeUploadCounters) saturatingUploadAdd(m_uploadDirectBytes, bytes, m_uploadCounterSaturated);
}
void Context::recordNativeUploadBufferCopy(std::uint64_t bytes) const noexcept {
    if (m_collectNativeUploadCounters) saturatingUploadAdd(m_uploadBufferBytes, bytes, m_uploadCounterSaturated);
}
void Context::recordNativeUploadImageCopy(std::uint64_t bytes, bool sizeKnown) const noexcept {
    if (!m_collectNativeUploadCounters) return;
    if (sizeKnown) saturatingUploadAdd(m_uploadImageBytes, bytes, m_uploadCounterSaturated);
    else saturatingUploadAdd(m_uploadUnknownImages, 1, m_uploadCounterSaturated);
}
NativeUploadSnapshot Context::nativeUploadSnapshot() const noexcept {
    return {m_collectNativeUploadCounters, m_uploadHostBytes.load(std::memory_order_relaxed),
        m_uploadDirectBytes.load(std::memory_order_relaxed), m_uploadBufferBytes.load(std::memory_order_relaxed),
        m_uploadImageBytes.load(std::memory_order_relaxed),
        m_uploadUnknownImages.load(std::memory_order_relaxed), m_uploadCounterSaturated.load(std::memory_order_relaxed)};
}

std::filesystem::path Context::resolveShaderPath(
    const std::filesystem::path& requested) const {
    if (requested.empty() || requested.is_absolute() || m_shaderBinaryDirectory.empty()) {
        return requested;
    }

    // mGFX create-info sites intentionally use stable logical paths prefixed
    // with "shaders/". The configured directory already denotes that folder,
    // so strip exactly one leading component rather than duplicating it.
    auto relative = requested;
    auto it = relative.begin();
    if (it != relative.end() && *it == "shaders") {
        ++it;
        std::filesystem::path stripped;
        for (; it != relative.end(); ++it) stripped /= *it;
        relative = std::move(stripped);
    }
    return m_shaderBinaryDirectory / relative;
}

VkSurfaceKHR Context::createPlatformSurface() const {
    if (!m_instance) {
        throw std::logic_error(
            "mgfx::vk::Context cannot create a surface without an instance");
    }
    if (m_window) return m_window->createSurface(m_instance->handle());
    if (m_surfaceFactory) return m_surfaceFactory(m_instance->handle());
    throw std::logic_error(
        "mgfx::vk::Context has neither a window nor an external surface factory");
}

SurfaceReplacementOutcome Context::replaceSurfaceForPresentation() {
    if (!m_window && !m_surfaceFactory) {
        throw std::logic_error(
            "mgfx::vk::Context surface replacement is unavailable in no-surface mode");
    }
    if (!m_instance || !m_device) {
        throw std::logic_error(
            "mgfx::vk::Context surface replacement requires a live instance and device");
    }

    // The caller has already retired and released the swapchain. Destroy the
    // old platform surface before asking for a replacement: some WSI backends
    // reject two VkSurfaceKHR objects for the same native window.
    m_surface.reset();
    VkSurfaceKHR rawSurface = createPlatformSurface();
    if (rawSurface == VK_NULL_HANDLE) {
        throw std::runtime_error(
            "mgfx::vk::Context surfaceFactory returned VK_NULL_HANDLE during replacement");
    }

    auto replacement = std::make_unique<Surface>(m_instance->handle(), rawSurface);
    VkBool32 presentSupported = VK_FALSE;
    const VkResult supportResult = vkGetPhysicalDeviceSurfaceSupportKHR(
        m_device->physical(), m_device->queueFamilies().present,
        replacement->handle(), &presentSupported);

    // Publish the new native generation even when the old logical device is
    // no longer compatible. Device reconstruction needs this exact surface.
    m_surface = std::move(replacement);
    if (m_surfaceGeneration != UINT64_MAX) ++m_surfaceGeneration;

    if (supportResult == VK_ERROR_DEVICE_LOST) {
        return {SurfaceReplacementStatus::DeviceLost,
                supportResult, m_surfaceGeneration};
    }
    if (supportResult != VK_SUCCESS) {
        throwVk("vkGetPhysicalDeviceSurfaceSupportKHR(replacement)",
                supportResult, __FILE__, __LINE__);
    }
    if (presentSupported != VK_TRUE) {
        return {SurfaceReplacementStatus::PresentQueueUnsupported,
                VK_ERROR_FEATURE_NOT_PRESENT, m_surfaceGeneration};
    }
    return {SurfaceReplacementStatus::Replaced, VK_SUCCESS, m_surfaceGeneration};
}

Surface& Context::surface() {
    if (!m_surface) {
        throw std::runtime_error(
            "mgfx::vk::Context has no native VkSurfaceKHR in no-surface mode");
    }
    return *m_surface;
}

const Surface& Context::surface() const {
    if (!m_surface) {
        throw std::runtime_error(
            "mgfx::vk::Context has no native VkSurfaceKHR in no-surface mode");
    }
    return *m_surface;
}

Window& Context::window() {
    if (!m_window) {
        throw std::runtime_error("mgfx::vk::Context has no GLFW Window; this is an external-surface context");
    }
    return *m_window;
}

const Window& Context::window() const {
    if (!m_window) {
        throw std::runtime_error("mgfx::vk::Context has no GLFW Window; this is an external-surface context");
    }
    return *m_window;
}

std::pair<int, int> Context::framebufferSize() const {
    if (m_window) return m_window->framebufferSize();
    if (m_framebufferSizeProvider) return m_framebufferSizeProvider();
    if (m_xrSwapchain && m_xrSwapchain->viewCount() > 0) {
        const auto extent = m_xrSwapchain->extent(0);
        return {static_cast<int>(extent.width), static_cast<int>(extent.height)};
    }
    return {0, 0};
}

bool Context::shouldClose() const {
    if (m_window) return m_window->shouldClose();
    return m_shouldCloseCallback ? m_shouldCloseCallback() : false;
}

void Context::pollEvents() const {
    if (m_window) {
        m_window->pollEvents();
        return;
    }
    if (m_pollEventsCallback) m_pollEventsCallback();
}

void Context::waitEvents() const {
    if (m_window) {
        m_window->waitEvents();
        return;
    }
    if (m_waitEventsCallback) m_waitEventsCallback();
}

bool Context::consumeResizedFlag() {
    if (m_window) return m_window->consumeResizedFlag();
    return m_consumeResizedCallback ? m_consumeResizedCallback() : false;
}

}  // namespace mgfx::vk
