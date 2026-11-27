#include "mgfx/vk/XRContext.h"
#include "mgfx/Version.h"
#include "mgfx/vk/XRDisplayRefresh.h"
#include "mgfx/vk/XRError.h"
#include "mgfx/core/ScopeGuard.h"

#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef __ANDROID__
#include <android/log.h>
#endif

namespace mgfx::vk {
namespace {

#ifdef MGFX_ENABLE_XR
[[nodiscard]] std::string xrFailureMessage(const char* operation, XrResult result) {
    return std::string("mgfx::vk::XRContext: ") + operation
        + " failed with XrResult " + std::to_string(static_cast<long long>(result));
}

void requireXr(XrResult result, const char* operation) {
    if (XR_FAILED(result)) throw XRError(xrFailureMessage(operation, result),
                                        static_cast<std::int32_t>(result));
}

template <typename Fn>
[[nodiscard]] Fn loadXrProc(XrInstance instance, const char* name) {
    PFN_xrVoidFunction raw = nullptr;
    requireXr(xrGetInstanceProcAddr(instance, name, &raw), name);
    if (!raw) {
        throw XRRequirementUnavailable(std::string("mgfx::vk::XRContext: missing OpenXR proc ") + name);
    }
    return reinterpret_cast<Fn>(raw);
}

[[nodiscard]] std::vector<XrExtensionProperties> enumerateInstanceExtensions() {
    constexpr std::uint32_t maxExtensions = 4096;
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        std::uint32_t count = 0;
        requireXr(xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr),
                  "xrEnumerateInstanceExtensionProperties(count)");
        if (count > maxExtensions)
            throw std::runtime_error("mgfx::vk::XRContext: extension inventory exceeds bound");
        std::vector<XrExtensionProperties> extensions(count);
        if (count == 0) return extensions;
        for (auto& extension : extensions) extension.type = XR_TYPE_EXTENSION_PROPERTIES;
        const auto capacity = count;
        const auto result = xrEnumerateInstanceExtensionProperties(
            nullptr, capacity, &count, extensions.data());
        if (result == XR_ERROR_SIZE_INSUFFICIENT) continue;
        requireXr(result, "xrEnumerateInstanceExtensionProperties(values)");
        if (count > capacity)
            throw std::runtime_error("mgfx::vk::XRContext: invalid extension inventory count");
        extensions.resize(count);
        return extensions;
    }
    throw std::runtime_error("mgfx::vk::XRContext: extension inventory did not stabilize");
}

[[nodiscard]] bool supportsInstanceExtension(
    const std::vector<XrExtensionProperties>& extensions, const char* name) {
    for (const auto& extension : extensions) {
        if (std::strcmp(extension.extensionName, name) == 0) return true;
    }
    return false;
}

void copyXrName(char* destination, std::size_t capacity, const char* source) {
    if (capacity == 0) return;
    std::snprintf(destination, capacity, "%s", source ? source : "");
}
#endif

} // namespace

XRContext::XRContext(const CreateInfo& info) {
    if (!validXRDisplayRefreshRequest(info.displayRefreshRateHz))
        throw std::invalid_argument("mgfx::vk::XRContext: refresh request must be zero or 90 Hz");
    if (!validFragmentDensityRequest({.backend = info.fragmentDensityBackend})) {
        throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::InvalidRequest,
            "mgfx::vk::XRContext: invalid density backend");
    }
    const bool densityRequested = info.fragmentDensityBackend == FragmentDensityBackend::FragmentDensityMap;
#ifdef MGFX_ENABLE_XR
    // A throwing constructor cannot run XRContext's destructor. Disarm on
    // normal completion, including the existing nonfatal no-system path.
    core::RollbackOnThrow rollback([this]() noexcept {
        if (m_instance != XR_NULL_HANDLE) xrDestroyInstance(m_instance);
        m_instance = XR_NULL_HANDLE;
        m_systemId = XR_NULL_SYSTEM_ID;
    });
#ifdef ANDROID
    // Android OpenXR loaders need Java VM/activity context before instance
    // creation. This is loader initialization, not XrSession ownership.
    if (info.required && (!info.androidVm || !info.androidActivity)) {
        throw std::invalid_argument(
            "mgfx::vk::XRContext: required Android XR needs Java VM and Activity context");
    }
    auto initializeLoader = loadXrProc<PFN_xrInitializeLoaderKHR>(
        XR_NULL_HANDLE, "xrInitializeLoaderKHR");
    XrLoaderInitInfoAndroidKHR loaderInfo{};
    loaderInfo.type = XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR;
    loaderInfo.applicationVM = info.androidVm;
    loaderInfo.applicationContext = info.androidActivity;
    requireXr(initializeLoader(
                  reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&loaderInfo)),
              "xrInitializeLoaderKHR");
#endif

    const auto runtimeExtensions = enumerateInstanceExtensions();
    const auto hasExtension = [&](const char* name) {
        return supportsInstanceExtension(runtimeExtensions, name);
    };
    m_fixedFoveationExtensions.queried = true;
    m_fixedFoveationExtensions.swapchainUpdateState = hasExtension("XR_FB_swapchain_update_state");
    m_fixedFoveationExtensions.foveation = hasExtension("XR_FB_foveation");
    m_fixedFoveationExtensions.configuration = hasExtension("XR_FB_foveation_configuration");
    m_fixedFoveationExtensions.vulkanImages = hasExtension("XR_FB_foveation_vulkan");
    m_fixedFoveationExtensions.vulkanSwapchainCreateInfo = hasExtension("XR_META_vulkan_swapchain_create_info");
    std::fprintf(stderr,
        "[mGFX::OpenXR] fixed-foveation extension advertisement: update=%d profile=%d "
        "configuration=%d Vulkan-map=%d Vulkan-flags=%d; advertisement only\n",
        int(m_fixedFoveationExtensions.swapchainUpdateState), int(m_fixedFoveationExtensions.foveation),
        int(m_fixedFoveationExtensions.configuration), int(m_fixedFoveationExtensions.vulkanImages),
        int(m_fixedFoveationExtensions.vulkanSwapchainCreateInfo));

    std::vector<const char*> extensions;
    if (!hasExtension(XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME)) {
        if (densityRequested) {
            throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::XRUnavailable,
                "mgfx::vk::XRContext: density requires XR_KHR_vulkan_enable2");
        }
        if (info.required || info.displayRefreshRateHz != 0.0f) {
            throw XRRequirementUnavailable(
                "mgfx::vk::XRContext: required XR_KHR_vulkan_enable2 is unavailable");
        }
        std::fprintf(stderr,
            "[mGFX::OpenXR] XR_KHR_vulkan_enable2 unavailable; XR presentation disabled.\n");
        return;
    }
    extensions.push_back(XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME);
    if (info.displayRefreshRateHz != 0.0f) {
        if (!hasExtension(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME))
            throw XRRequirementUnavailable("mgfx::vk::XRContext: XR_FB_display_refresh_rate unavailable");
        extensions.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    }
    if (densityRequested) {
        if (!m_fixedFoveationExtensions.advertisesFixedVulkanFamily()) {
            throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::XRFamilyMissing,
                "mgfx::vk::XRContext: required fixed Vulkan foveation family unavailable");
        }
        extensions.push_back("XR_FB_swapchain_update_state");
        extensions.push_back("XR_FB_foveation");
        extensions.push_back("XR_FB_foveation_configuration");
        extensions.push_back("XR_FB_foveation_vulkan");
        // Physical-device queries occur later. Preserve the option to request
        // explicit runtime image flags when that later contract requires it.
        if (m_fixedFoveationExtensions.vulkanSwapchainCreateInfo) {
            extensions.push_back("XR_META_vulkan_swapchain_create_info");
        }
    }
    if (hasExtension(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME)) {
        extensions.push_back(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
    }

#ifdef ANDROID
    if (!info.androidVm || !info.androidActivity) {
        throw std::runtime_error(
            "mgfx::vk::XRContext: Android XR requires Java VM and Activity context");
    }
    if (!hasExtension(XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME)) {
        if (info.required) {
            throw XRRequirementUnavailable(
                "mgfx::vk::XRContext: required XR_KHR_android_create_instance is unavailable");
        }
        throw std::runtime_error(
            "mgfx::vk::XRContext: XR_KHR_android_create_instance is unavailable");
    }
    extensions.push_back(XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME);

    XrInstanceCreateInfoAndroidKHR androidCreateInfo{};
    androidCreateInfo.type = XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR;
    androidCreateInfo.applicationVM = info.androidVm;
    androidCreateInfo.applicationActivity = info.androidActivity;
#endif

    XrInstanceCreateInfo createInfo{};
    createInfo.type = XR_TYPE_INSTANCE_CREATE_INFO;
#ifdef ANDROID
    createInfo.next = &androidCreateInfo;
#endif
    createInfo.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
    createInfo.enabledExtensionNames = extensions.data();
    copyXrName(createInfo.applicationInfo.applicationName,
               XR_MAX_APPLICATION_NAME_SIZE, info.appName);
    createInfo.applicationInfo.applicationVersion = 1;
    copyXrName(createInfo.applicationInfo.engineName,
               XR_MAX_ENGINE_NAME_SIZE, mgfx::version::label);
    createInfo.applicationInfo.engineVersion = mgfx::version::packed;
    createInfo.applicationInfo.apiVersion = XR_CURRENT_API_VERSION;

    const XrResult createResult = xrCreateInstance(&createInfo, &m_instance);
    if (XR_FAILED(createResult)) {
        m_instance = XR_NULL_HANDLE; // Failed creation grants no handle ownership.
        if (densityRequested) {
            throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::XRInstanceCreationFailed,
                "mgfx::vk::XRContext: density XR instance creation failed", createResult);
        }
        if (info.required || info.displayRefreshRateHz != 0.0f) requireXr(createResult, "xrCreateInstance");
        std::fprintf(stderr,
            "[mGFX::OpenXR] xrCreateInstance failed (%lld); XR presentation disabled.\n",
            static_cast<long long>(createResult));
        return;
    }

    XrSystemGetInfo systemInfo{};
    systemInfo.type = XR_TYPE_SYSTEM_GET_INFO;
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    const XrResult systemResult = xrGetSystem(m_instance, &systemInfo, &m_systemId);
    if (XR_FAILED(systemResult)) {
        if (densityRequested) {
            throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::XRSystemUnavailable,
                "mgfx::vk::XRContext: density HMD system unavailable", systemResult);
        }
        if (info.required || info.displayRefreshRateHz != 0.0f) requireXr(systemResult, "xrGetSystem(HMD)");
        std::fprintf(stderr,
            "[mGFX::OpenXR] xrGetSystem(HMD) failed (%lld); XR presentation disabled.\n",
            static_cast<long long>(systemResult));
        m_systemId = XR_NULL_SYSTEM_ID;
    }
    if (densityRequested) {
        m_fixedFoveationEnablement.familyEnabled = true;
        m_fixedFoveationEnablement.vulkanSwapchainCreateInfoEnabled =
            m_fixedFoveationExtensions.vulkanSwapchainCreateInfo;
        std::fprintf(stderr,
            "[mGFX::OpenXR] fixed-foveation family enabled; Vulkan-flags=%d; no profile/map active\n",
            int(m_fixedFoveationEnablement.vulkanSwapchainCreateInfoEnabled));
    }
    m_displayRefreshExtensionEnabled = info.displayRefreshRateHz != 0.0f;
    rollback.commit();
#else
    if (densityRequested) {
        throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::XRUnavailable,
            "mgfx::vk::XRContext: density requires an XR-enabled build");
    }
    if (info.required || info.displayRefreshRateHz != 0.0f) {
        throw XRRequirementUnavailable("mgfx::vk::XRContext: required XR needs an XR-enabled build");
    }
#endif
}

XRContext::~XRContext() {
#ifdef MGFX_ENABLE_XR
    if (m_instance != XR_NULL_HANDLE) {
        xrDestroyInstance(m_instance);
        m_instance = XR_NULL_HANDLE;
        m_systemId = XR_NULL_SYSTEM_ID;
    }
#endif
}

bool XRContext::isValid() const noexcept {
#ifdef MGFX_ENABLE_XR
    return m_instance != XR_NULL_HANDLE && m_systemId != XR_NULL_SYSTEM_ID;
#else
    return false;
#endif
}

void XRContext::validateVulkanApiVersion(std::uint32_t requestedApiVersion) const {
#ifdef MGFX_ENABLE_XR
    if (!isValid()) {
        throw std::logic_error("mgfx::vk::XRContext: Vulkan requirements requested without a live XR system");
    }
    const auto getRequirements = loadXrProc<PFN_xrGetVulkanGraphicsRequirements2KHR>(
        m_instance, "xrGetVulkanGraphicsRequirements2KHR");
    XrGraphicsRequirementsVulkan2KHR requirements{};
    requirements.type = XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR;
    requireXr(getRequirements(m_instance, m_systemId, &requirements),
              "xrGetVulkanGraphicsRequirements2KHR");
    // Vk API versions and XrVersion use different bit layouts. The runtime
    // reports major/minor through XR_MAKE_VERSION and ignores Vulkan patches.
    const XrVersion requestedXrVersion = XR_MAKE_VERSION(
        VK_API_VERSION_MAJOR(requestedApiVersion),
        VK_API_VERSION_MINOR(requestedApiVersion), 0);
    const unsigned requestedMajor = VK_API_VERSION_MAJOR(requestedApiVersion);
    const unsigned requestedMinor = VK_API_VERSION_MINOR(requestedApiVersion);
#ifdef __ANDROID__
    __android_log_print(ANDROID_LOG_INFO, "mGFX-XR",
#else
    std::fprintf(stderr,
#endif
        "Vulkan request=%u.%u OpenXR minimum=%u.%u tested-maximum=%u.%u\n",
        requestedMajor, requestedMinor,
        static_cast<unsigned>(XR_VERSION_MAJOR(requirements.minApiVersionSupported)),
        static_cast<unsigned>(XR_VERSION_MINOR(requirements.minApiVersionSupported)),
        static_cast<unsigned>(XR_VERSION_MAJOR(requirements.maxApiVersionSupported)),
        static_cast<unsigned>(XR_VERSION_MINOR(requirements.maxApiVersionSupported)));
    if (requestedXrVersion < requirements.minApiVersionSupported) {
        throw XRRequirementUnavailable(
            "mgfx::vk::XRContext: Vulkan request is below the OpenXR runtime minimum");
    }
    // The maximum is the runtime's tested version, not a mandatory ceiling
    // (OpenXR graphics-requirements contract). A newer request still crosses
    // runtime-owned Vulkan creation and Device's API/feature admission; neither
    // the request nor required Vulkan 1.3 features are silently downgraded.
#else
    (void)requestedApiVersion;
#endif
}

VkResult XRContext::createVulkanInstance(
    const VkInstanceCreateInfo& createInfo,
    VkInstance& outInstance) const {
#ifdef MGFX_ENABLE_XR
    if (!isValid()) return VK_ERROR_INITIALIZATION_FAILED;
    const auto createInstance = loadXrProc<PFN_xrCreateVulkanInstanceKHR>(
        m_instance, "xrCreateVulkanInstanceKHR");

    XrVulkanInstanceCreateInfoKHR xrCreateInfo{};
    xrCreateInfo.type = XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR;
    xrCreateInfo.systemId = m_systemId;
    xrCreateInfo.createFlags = 0;
    xrCreateInfo.pfnGetInstanceProcAddr = vkGetInstanceProcAddr;
    xrCreateInfo.vulkanCreateInfo = &createInfo;
    xrCreateInfo.vulkanAllocator = nullptr;

    VkResult vulkanResult = VK_ERROR_INITIALIZATION_FAILED;
    const XrResult xrResult = createInstance(
        m_instance, &xrCreateInfo, &outInstance, &vulkanResult);
    requireXr(xrResult, "xrCreateVulkanInstanceKHR");
    return vulkanResult;
#else
    (void)createInfo;
    (void)outInstance;
    return VK_ERROR_FEATURE_NOT_PRESENT;
#endif
}

VkPhysicalDevice XRContext::getVulkanPhysicalDevice(VkInstance vkInstance) const {
#ifdef MGFX_ENABLE_XR
    if (!isValid()) return VK_NULL_HANDLE;
    const auto getDevice = loadXrProc<PFN_xrGetVulkanGraphicsDevice2KHR>(
        m_instance, "xrGetVulkanGraphicsDevice2KHR");

    XrVulkanGraphicsDeviceGetInfoKHR getInfo{};
    getInfo.type = XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR;
    getInfo.systemId = m_systemId;
    getInfo.vulkanInstance = vkInstance;

    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    requireXr(getDevice(m_instance, &getInfo, &physicalDevice),
              "xrGetVulkanGraphicsDevice2KHR");
    return physicalDevice;
#else
    (void)vkInstance;
    return VK_NULL_HANDLE;
#endif
}

VkResult XRContext::createVulkanDevice(
    VkPhysicalDevice physicalDevice,
    const VkDeviceCreateInfo& createInfo,
    VkDevice& outDevice) const {
#ifdef MGFX_ENABLE_XR
    if (!isValid()) return VK_ERROR_INITIALIZATION_FAILED;
    const auto createDevice = loadXrProc<PFN_xrCreateVulkanDeviceKHR>(
        m_instance, "xrCreateVulkanDeviceKHR");

    XrVulkanDeviceCreateInfoKHR xrCreateInfo{};
    xrCreateInfo.type = XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR;
    xrCreateInfo.systemId = m_systemId;
    xrCreateInfo.createFlags = 0;
    xrCreateInfo.pfnGetInstanceProcAddr = vkGetInstanceProcAddr;
    xrCreateInfo.vulkanPhysicalDevice = physicalDevice;
    xrCreateInfo.vulkanCreateInfo = &createInfo;
    xrCreateInfo.vulkanAllocator = nullptr;

    VkResult vulkanResult = VK_ERROR_INITIALIZATION_FAILED;
    const XrResult xrResult = createDevice(
        m_instance, &xrCreateInfo, &outDevice, &vulkanResult);
    requireXr(xrResult, "xrCreateVulkanDeviceKHR");
    return vulkanResult;
#else
    (void)physicalDevice;
    (void)createInfo;
    (void)outDevice;
    return VK_ERROR_FEATURE_NOT_PRESENT;
#endif
}

std::vector<const char*> XRContext::requiredVulkanInstanceExtensions() const {
    return {};
}

} // namespace mgfx::vk
