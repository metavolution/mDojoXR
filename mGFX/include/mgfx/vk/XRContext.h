#pragma once
// Declared engine baseline: mGFX-v0.2.0-alpha01 (2026-11-10).

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>
#include "mgfx/vk/FragmentDensityMapPolicy.h"

#ifdef MGFX_ENABLE_XR
#ifdef ANDROID
#define XR_USE_PLATFORM_ANDROID
#include <jni.h>
#endif
#define XR_USE_GRAPHICS_API_VULKAN
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#endif

namespace mgfx::vk {

// A required bootstrap capability is absent. This is not an observed native
// API failure and carries no fabricated XrResult; identical retries cannot fix it.
class XRRequirementUnavailable final : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Owns the OpenXR instance/system and the XR_KHR_vulkan_enable2 bootstrap.
//
// [EDUCATIONAL] OpenXR and Vulkan share one physical GPU and one VkDevice in
// an XR application.  The OpenXR runtime therefore participates in Vulkan
// creation instead of merely being told about an arbitrary device afterwards.
// Keeping these calls here gives Context one coherent bootstrap route:
//
//   XrInstance/System
//       -> validate Vulkan API range
//       -> xrCreateVulkanInstanceKHR
//       -> xrGetVulkanGraphicsDevice2KHR
//       -> xrCreateVulkanDeviceKHR
//       -> graphics-backed XrSession
//
// The Vk*CreateInfo structures still come from mGFX, so feature/queue policy
// remains renderer-owned while runtime-required Vulkan details remain XR-owned.
class XRContext {
public:
    struct CreateInfo {
        const char* appName = "mGFX XR";
        void* androidVm = nullptr;
        void* androidActivity = nullptr;
        FragmentDensityBackend fragmentDensityBackend = FragmentDensityBackend::Existing;
        // Optional callers retain the existing nonfatal no-system fallback.
        bool required = false;
        float displayRefreshRateHz = 0.0f;
    };

    explicit XRContext(const CreateInfo& info);
    ~XRContext();

    [[nodiscard]] bool isValid() const noexcept;
    [[nodiscard]] bool displayRefreshExtensionEnabled() const noexcept { return m_displayRefreshExtensionEnabled; }
    // Runtime extension advertisement, independent of successful enablement.
    [[nodiscard]] const XRFixedFoveationExtensions& fixedFoveationExtensions() const noexcept {
        return m_fixedFoveationExtensions;
    }
    [[nodiscard]] const XRFixedFoveationEnablement& fixedFoveationEnablement() const noexcept {
        return m_fixedFoveationEnablement;
    }

    // Check the runtime minimum using XrVersion encoding. Its tested maximum
    // is diagnostic; runtime-owned Vulkan creation and Device API/feature
    // admission qualify newer requests. The Vulkan 1.3 contract is not lowered.
    void validateVulkanApiVersion(std::uint32_t requestedApiVersion) const;

    // Coherent XR_KHR_vulkan_enable2 creation route. The returned VkResult is
    // the Vulkan driver's result; OpenXR API failures throw with stage context.
    [[nodiscard]] VkResult createVulkanInstance(
        const VkInstanceCreateInfo& createInfo,
        VkInstance& outInstance) const;

    [[nodiscard]] VkPhysicalDevice getVulkanPhysicalDevice(
        VkInstance vkInstance) const;

    [[nodiscard]] VkResult createVulkanDevice(
        VkPhysicalDevice physicalDevice,
        const VkDeviceCreateInfo& createInfo,
        VkDevice& outDevice) const;

    std::vector<const char*> requiredVulkanInstanceExtensions() const;

#ifdef MGFX_ENABLE_XR
    [[nodiscard]] XrInstance getInstance() const noexcept { return m_instance; }
    [[nodiscard]] XrSystemId getSystemId() const noexcept { return m_systemId; }
#endif

private:
    bool m_displayRefreshExtensionEnabled = false;
    XRFixedFoveationExtensions m_fixedFoveationExtensions{};
    XRFixedFoveationEnablement m_fixedFoveationEnablement{};
    mutable std::vector<std::string> m_requiredInstanceExtensionsStorage;
#ifdef MGFX_ENABLE_XR
    XrInstance m_instance = XR_NULL_HANDLE;
    XrSystemId m_systemId = XR_NULL_SYSTEM_ID;
#endif
};

} // namespace mgfx::vk
