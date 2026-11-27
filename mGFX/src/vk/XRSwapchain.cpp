#include "mgfx/vk/XRSwapchain.h"
#include "mgfx/vk/XREyeExtentPolicy.h"
#include "mgfx/vk/FrameTiming.h"
#include <cmath>

#include <algorithm>
#include <array>
#include "mgfx/vk/XRContext.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/XRError.h"
#include "mgfx/core/ScopeGuard.h"
#ifdef MGFX_ENABLE_XR
#include "mgfx/vk/XRSpaceTracking.h"
#endif

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace mgfx::vk {

#ifdef MGFX_ENABLE_XR
namespace {

[[noreturn]] void throwXr(const char* operation, XrResult result) {
    throw XRError(
        std::string("mgfx::vk::XRSwapchain: ") + operation +
        " failed with XrResult " + std::to_string(static_cast<int>(result)),
        static_cast<std::int32_t>(result));
}

void requireXr(XrResult result, const char* operation) {
    if (XR_FAILED(result)) throwXr(operation, result);
}

template <typename Fn>
[[nodiscard]] Fn requireFoveationProc(XrInstance instance, const char* name) {
    PFN_xrVoidFunction function = nullptr;
    const XrResult result = xrGetInstanceProcAddr(instance, name, &function);
    if (XR_FAILED(result) || !function) {
        throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::FoveationResourcesUnavailable,
            name, result);
    }
    return reinterpret_cast<Fn>(function);
}

// Profiles may be destroyed after successful xrUpdateSwapchainFB: the runtime
// retains their parameters. This scope owns the handle even on partial failure.
class ScopedFoveationProfile {
public:
    ScopedFoveationProfile(XrInstance instance, XrSession session, const XRFixedFoveationRequest& request)
        : m_destroy(requireFoveationProc<PFN_xrDestroyFoveationProfileFB>(instance, "xrDestroyFoveationProfileFB")),
          m_update(requireFoveationProc<PFN_xrUpdateSwapchainFB>(instance, "xrUpdateSwapchainFB")) {
        const auto create = requireFoveationProc<PFN_xrCreateFoveationProfileFB>(
            instance, "xrCreateFoveationProfileFB");
        XrFoveationLevelProfileCreateInfoFB levelInfo{XR_TYPE_FOVEATION_LEVEL_PROFILE_CREATE_INFO_FB};
        switch (request.level) {
        case XRFixedFoveationLevel::None:   levelInfo.level = XR_FOVEATION_LEVEL_NONE_FB; break;
        case XRFixedFoveationLevel::Low:    levelInfo.level = XR_FOVEATION_LEVEL_LOW_FB; break;
        case XRFixedFoveationLevel::Medium: levelInfo.level = XR_FOVEATION_LEVEL_MEDIUM_FB; break;
        case XRFixedFoveationLevel::High:   levelInfo.level = XR_FOVEATION_LEVEL_HIGH_FB; break;
        }
        levelInfo.verticalOffset = 0.0f;
        levelInfo.dynamic = request.dynamic
            ? XR_FOVEATION_DYNAMIC_LEVEL_ENABLED_FB
            : XR_FOVEATION_DYNAMIC_DISABLED_FB;
        XrFoveationProfileCreateInfoFB info{XR_TYPE_FOVEATION_PROFILE_CREATE_INFO_FB};
        info.next = &levelInfo;
        XrFoveationProfileFB handle = XR_NULL_HANDLE;
        const XrResult result = create(session, &info, &handle);
        if (XR_FAILED(result) || handle == XR_NULL_HANDLE) {
            throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::FoveationResourcesUnavailable,
                "xrCreateFoveationProfileFB", result);
        }
        m_handle = handle;
    }
    ~ScopedFoveationProfile() { if (m_handle != XR_NULL_HANDLE) m_destroy(m_handle); }
    ScopedFoveationProfile(const ScopedFoveationProfile&) = delete;
    ScopedFoveationProfile& operator=(const ScopedFoveationProfile&) = delete;

    void apply(XrSwapchain swapchain) const {
        XrSwapchainStateFoveationFB state{XR_TYPE_SWAPCHAIN_STATE_FOVEATION_FB};
        state.profile = m_handle;
        const XrResult result = m_update(swapchain, reinterpret_cast<const XrSwapchainStateBaseHeaderFB*>(&state));
        if (XR_FAILED(result)) {
            throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::FoveationResourcesUnavailable,
                "xrUpdateSwapchainFB(fixed profile)", result);
        }
    }

private:
    PFN_xrDestroyFoveationProfileFB m_destroy;
    PFN_xrUpdateSwapchainFB m_update;
    XrFoveationProfileFB m_handle = XR_NULL_HANDLE;
};

XRTrackingSampleResult trackingFailure(XRTrackingSampleStage stage, XrResult result) {
    return {
        XRTrackingSampleStatus::Failure,
        stage,
        static_cast<std::int32_t>(result),
    };
}

XRTrackingSampleStage frameStageToTrackingStage(XRFrameStage stage) noexcept {
    switch (stage) {
        case XRFrameStage::PollEvents: return XRTrackingSampleStage::PollEvents;
        case XRFrameStage::BeginSession: return XRTrackingSampleStage::BeginSession;
        case XRFrameStage::EndSession: return XRTrackingSampleStage::EndSession;
        case XRFrameStage::WaitFrame: return XRTrackingSampleStage::WaitFrame;
        case XRFrameStage::BeginFrame: return XRTrackingSampleStage::BeginFrame;
        default: return XRTrackingSampleStage::None;
    }
}

void copyPose(const XrPosef& pose, XRPoseSample& out) noexcept {
    out.position[0] = pose.position.x;
    out.position[1] = pose.position.y;
    out.position[2] = pose.position.z;
    out.orientation[0] = pose.orientation.x;
    out.orientation[1] = pose.orientation.y;
    out.orientation[2] = pose.orientation.z;
    out.orientation[3] = pose.orientation.w;
}

}  // namespace
#endif

XRSwapchain::XRSwapchain(XRContext& xrContext, VkInstance vkInstance, const Device& device)
    : m_xrContext(xrContext),
      m_device(device),
      m_vkInstance(vkInstance),
      m_vkPhysicalDevice(device.physical()),
      m_vkDevice(device.logical()) {
#ifdef MGFX_ENABLE_XR
    m_frameState.type = XR_TYPE_FRAME_STATE;
    m_frameState.next = nullptr;
#endif
}

XRSwapchain::~XRSwapchain() {
    destroyResources();
}

void XRSwapchain::destroyResources() noexcept {
#ifdef MGFX_ENABLE_XR
    // Application-created Vulkan views must die before their runtime-owned
    // VkImage handles disappear with the XrSwapchain.
    for (auto& eye : m_swapchains) {
        for (const auto& density : eye.densityImages) {
            if (density.view != VK_NULL_HANDLE) vkDestroyImageView(m_vkDevice, density.view, nullptr);
        }
        for (auto view : eye.arrayImageViews) {
            if (view != VK_NULL_HANDLE) {
                vkDestroyImageView(m_vkDevice, view, nullptr);
            }
        }
        for (auto view : eye.rightLayerImageViews) {
            if (view != VK_NULL_HANDLE) {
                vkDestroyImageView(m_vkDevice, view, nullptr);
            }
        }
        for (auto view : eye.imageViews) {
            if (view != VK_NULL_HANDLE) {
                vkDestroyImageView(m_vkDevice, view, nullptr);
            }
        }
        if (eye.handle != XR_NULL_HANDLE) {
            xrDestroySwapchain(eye.handle);
        }
    }
    m_swapchains.clear();

    if (m_leftHandSpace != XR_NULL_HANDLE) xrDestroySpace(m_leftHandSpace);
    if (m_rightHandSpace != XR_NULL_HANDLE) xrDestroySpace(m_rightHandSpace);
    if (m_viewSpace != XR_NULL_HANDLE) xrDestroySpace(m_viewSpace);
    if (m_appSpace != XR_NULL_HANDLE) xrDestroySpace(m_appSpace);
    if (m_actionSet != XR_NULL_HANDLE) xrDestroyActionSet(m_actionSet);
    if (m_session != XR_NULL_HANDLE) xrDestroySession(m_session);
    m_leftHandSpace = m_rightHandSpace = m_viewSpace = m_appSpace = XR_NULL_HANDLE;
    m_actionSet = XR_NULL_HANDLE;
    m_session = XR_NULL_HANDLE;
    m_views.clear();
#endif
    m_stereoArraySwapchain = false;
    m_logicalViewCount = 0;
    m_fixedFoveationState.reset();
    m_generation = 0;
    m_colorFormat = VK_FORMAT_UNDEFINED;
    m_presentationExtent = {0, 0};
}

void XRSwapchain::initialize(uint32_t queueFamilyIndex, uint32_t queueIndex,
                             bool diagnosticTest, float eyeRenderScale,
                             std::optional<VkExtent2D> fixedEyeExtent,
                             std::optional<XRFixedFoveationRequest> fixedFoveation,
                             XRDiagnosticViewRecipe diagnosticRecipe,
                             float displayRefreshRateHz) {
    if (!validXRDisplayRefreshRequest(displayRefreshRateHz))
        throw std::invalid_argument("invalid XR display refresh request");
    if (displayRefreshRateHz != 0.0f && !m_xrContext.displayRefreshExtensionEnabled())
        throw XRRequirementUnavailable("requested XR display refresh extension not enabled");
    m_displayRefreshFacts.requestedHz = displayRefreshRateHz;
    m_displayRefreshFacts.extensionEnabled = m_xrContext.displayRefreshExtensionEnabled();
    m_displayRefreshFacts.requestStatus = displayRefreshRateHz == 0.0f
        ? XRDisplayRefreshRequestStatus::Disabled : XRDisplayRefreshRequestStatus::Pending;
    requireXREyeExtentRequest(eyeRenderScale, fixedEyeExtent);
    if (diagnosticTest && !diagnosticRecipe.valid())
        throw std::invalid_argument("invalid XR diagnostic view recipe");
    if (m_initializationAttempted) throw std::logic_error("XRSwapchain initialization is one-shot");
    m_initializationAttempted = true;
    if (fixedFoveation &&
        (!validXRFixedFoveationRequest(*fixedFoveation) || diagnosticTest ||
         !m_xrContext.isValid() || !m_xrContext.fixedFoveationEnablement().familyEnabled ||
         !m_xrContext.fixedFoveationEnablement().vulkanSwapchainCreateInfoEnabled ||
         !m_device.fragmentDensityDevicePlan().fragmentDensityMap ||
         !m_device.fragmentDensityDevicePlan().deferredMapViews ||
         m_device.fragmentDensityDevicePlan().attachmentShadingRate)) {
        throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::FoveationResourcesUnavailable,
            "XR fixed-profile owner requires explicit R8G8 contract, enabled density/deferred/META "
            "and non-diagnostic transport");
    }
    m_diagnosticTest = diagnosticTest;
    m_diagnosticRecipe = diagnosticRecipe;
#ifdef MGFX_ENABLE_XR
    if (!m_xrContext.isValid()) return;
    core::RollbackOnThrow initializationRollback([this]() noexcept { destroyResources(); });

    const XrInstance instance = m_xrContext.getInstance();
    const XrSystemId systemId = m_xrContext.getSystemId();
    if (displayRefreshRateHz != 0.0f) {
        auto load = [instance](const char* name) {
            PFN_xrVoidFunction fn = nullptr;
            const XrResult result = xrGetInstanceProcAddr(instance, name, &fn);
            if (XR_FAILED(result)) throwXr(name, result);
            if (!fn) throw XRRequirementUnavailable(std::string("missing OpenXR refresh function: ") + name);
            return fn;
        };
        m_enumerateDisplayRefreshRates = reinterpret_cast<PFN_xrEnumerateDisplayRefreshRatesFB>(load("xrEnumerateDisplayRefreshRatesFB"));
        m_requestDisplayRefreshRate = reinterpret_cast<PFN_xrRequestDisplayRefreshRateFB>(load("xrRequestDisplayRefreshRateFB"));
        m_getDisplayRefreshRate = reinterpret_cast<PFN_xrGetDisplayRefreshRateFB>(load("xrGetDisplayRefreshRateFB"));
    }

    XrGraphicsBindingVulkan2KHR graphicsBinding{};
    graphicsBinding.type = XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR;
    graphicsBinding.instance = m_vkInstance;
    graphicsBinding.physicalDevice = m_vkPhysicalDevice;
    graphicsBinding.device = m_vkDevice;
    graphicsBinding.queueFamilyIndex = queueFamilyIndex;
    graphicsBinding.queueIndex = queueIndex;

    XrSessionCreateInfo sessionInfo{};
    sessionInfo.type = XR_TYPE_SESSION_CREATE_INFO;
    sessionInfo.next = &graphicsBinding;
    sessionInfo.systemId = systemId;
    XrSession session = XR_NULL_HANDLE;
    requireXr(xrCreateSession(instance, &sessionInfo, &session), "xrCreateSession");
    m_session = session;
    std::optional<ScopedFoveationProfile> profile;
    if (fixedFoveation) profile.emplace(instance, m_session, *fixedFoveation);

    PFN_xrPerfSettingsSetPerformanceLevelEXT pfnPerfSettings = nullptr;
    if (XR_SUCCEEDED(xrGetInstanceProcAddr(
            instance, "xrPerfSettingsSetPerformanceLevelEXT",
            reinterpret_cast<PFN_xrVoidFunction*>(&pfnPerfSettings))) &&
        pfnPerfSettings) {
        pfnPerfSettings(m_session, XR_PERF_SETTINGS_DOMAIN_CPU_EXT,
                        XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT);
        pfnPerfSettings(m_session, XR_PERF_SETTINGS_DOMAIN_GPU_EXT,
                        XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT);
    }

    initializeActions();

    XrSessionActionSetsAttachInfo attachInfo{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attachInfo.countActionSets = 1;
    attachInfo.actionSets = &m_actionSet;
    requireXr(xrAttachSessionActionSets(m_session, &attachInfo),
              "xrAttachSessionActionSets");

    XrActionSpaceCreateInfo actionSpaceInfo{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    actionSpaceInfo.action = m_poseAction;
    actionSpaceInfo.poseInActionSpace.orientation.w = 1.0f;

    actionSpaceInfo.subactionPath = m_leftHandPath;
    requireXr(xrCreateActionSpace(m_session, &actionSpaceInfo, &m_leftHandSpace),
              "xrCreateActionSpace(left)");
    actionSpaceInfo.subactionPath = m_rightHandPath;
    requireXr(xrCreateActionSpace(m_session, &actionSpaceInfo, &m_rightHandSpace),
              "xrCreateActionSpace(right)");

    // LOCAL is the canonical stationary reference for the current product
    // semantics. It is deliberately not treated as a measured floor. Keeping
    // tracking and stereo views in one reference space avoids a hidden
    // coordinate transform between evidence and presentation.
    XrReferenceSpaceCreateInfo spaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    spaceInfo.poseInReferenceSpace.orientation.w = 1.0f;
    requireXr(xrCreateReferenceSpace(m_session, &spaceInfo, &m_appSpace),
              "xrCreateReferenceSpace(LOCAL)");

    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    requireXr(xrCreateReferenceSpace(m_session, &spaceInfo, &m_viewSpace),
              "xrCreateReferenceSpace(VIEW)");

    uint32_t viewCount = 0;
    requireXr(xrEnumerateViewConfigurationViews(
                  instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                  0, &viewCount, nullptr),
              "xrEnumerateViewConfigurationViews(count)");
    if (viewCount == 0 || viewCount > 2) {
        throw std::runtime_error(
            "mgfx::vk::XRSwapchain: renderer currently supports one or two XR views");
    }

    std::vector<XrViewConfigurationView> viewConfigs(
        viewCount, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    requireXr(xrEnumerateViewConfigurationViews(
                  instance, systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                  viewCount, &viewCount, viewConfigs.data()),
              "xrEnumerateViewConfigurationViews(values)");
    if (viewCount == 0 || viewCount > viewConfigs.size())
        throw std::runtime_error("mgfx::vk::XRSwapchain: runtime changed its view count during enumeration");

    // Resolve every view before allocating either eye. A fixed request must
    // fit both the runtime and the Vulkan attachment limits, without shrinking.
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(m_vkPhysicalDevice, &properties);
    const auto& limits = properties.limits;
    std::array<VkExtent2D, 2> eyeExtents{};
    for (uint32_t i = 0; i < viewCount; ++i) {
        m_recommendedExtents[i] = {viewConfigs[i].recommendedImageRectWidth,
                                  viewConfigs[i].recommendedImageRectHeight};
        eyeExtents[i] = resolveXREyeExtent(m_recommendedExtents[i],
            {viewConfigs[i].maxImageRectWidth, viewConfigs[i].maxImageRectHeight},
            eyeRenderScale, fixedEyeExtent);
        if (eyeExtents[i].width > std::min(limits.maxImageDimension2D, limits.maxFramebufferWidth) ||
            eyeExtents[i].height > std::min(limits.maxImageDimension2D, limits.maxFramebufferHeight))
            throw std::runtime_error("mgfx::vk::XRSwapchain: eye extent exceeds Vulkan attachment limits");
    }

    uint32_t formatCount = 0;
    requireXr(xrEnumerateSwapchainFormats(m_session, 0, &formatCount, nullptr),
              "xrEnumerateSwapchainFormats(count)");
    if (formatCount == 0) {
        throw std::runtime_error("mgfx::vk::XRSwapchain: runtime exposed no color format");
    }
    std::vector<int64_t> formats(formatCount);
    requireXr(xrEnumerateSwapchainFormats(
                  m_session, formatCount, &formatCount, formats.data()),
              "xrEnumerateSwapchainFormats(values)");

    int64_t chosenFormat = formats.front();
    for (const int64_t preferred : {
             static_cast<int64_t>(VK_FORMAT_R8G8B8A8_SRGB),
             static_cast<int64_t>(VK_FORMAT_B8G8R8A8_SRGB)}) {
        if (std::find(formats.begin(), formats.end(), preferred) != formats.end()) {
            chosenFormat = preferred;
            break;
        }
    }

    m_colorFormat = static_cast<VkFormat>(chosenFormat);
    m_presentationExtent = {0, 0};
    m_logicalViewCount = viewCount;
    const auto& fdmCaps = m_device.fragmentDensityMapCapabilities();
    const bool foveationSupportsStereoArray = !fixedFoveation.has_value() ||
        (fdmCaps.queried && fdmCaps.maxSubsampledArrayLayers >= 2u &&
         fdmCaps.maxMapImageArrayLayers >= 2u);
    const bool wantStereoArray = (viewCount == 2u) &&
        foveationSupportsStereoArray &&
        m_device.supportsMultiview() &&
        eyeExtents[0].width == eyeExtents[1].width &&
        eyeExtents[0].height == eyeExtents[1].height;
    m_stereoArraySwapchain = wantStereoArray;
    const uint32_t swapchainCount = wantStereoArray ? 1u : viewCount;

    m_swapchains.resize(swapchainCount);
    for (uint32_t i = 0; i < swapchainCount; ++i) {
        XrSwapchainCreateInfo swapchainInfo{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        XrSwapchainCreateInfoFoveationFB foveationInfo{XR_TYPE_SWAPCHAIN_CREATE_INFO_FOVEATION_FB};
        XrVulkanSwapchainCreateInfoMETA vulkanInfo{XR_TYPE_VULKAN_SWAPCHAIN_CREATE_INFO_META};
        if (fixedFoveation) {
            if ((m_device.attachmentSampleCounts(m_colorFormat,
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, eyeExtents[i],
                    VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT) & VK_SAMPLE_COUNT_1_BIT) == 0) {
                throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::FoveationResourcesUnavailable,
                    "XR subsampled color image tuple unavailable");
            }
            foveationInfo.flags = XR_SWAPCHAIN_CREATE_FOVEATION_FRAGMENT_DENSITY_MAP_BIT_FB;
            vulkanInfo.additionalCreateFlags = VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT;
            foveationInfo.next = &vulkanInfo;
            swapchainInfo.next = &foveationInfo;
        }
        // Ordinary play requests no additional image usage. The explicit
        // capture mode negotiates transfer source only for the left eye;
        // unsupported usage must not prevent live presentation from starting.
        swapchainInfo.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        const char* captureRequest = std::getenv("MGFX_XR_CAPTURE");
        const bool liveCapture = !m_diagnosticTest && i == 0 && !fixedFoveation &&
            captureRequest && std::strcmp(captureRequest, "1") == 0;
        if (m_diagnosticTest || liveCapture)
            swapchainInfo.usageFlags |= XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT;
        swapchainInfo.format = chosenFormat;
        // Runtime color images are single-sample, including direct MSAA's
        // inline resolve destination. Application MSAA/depth are separate.
        swapchainInfo.sampleCount = 1;
        const VkExtent2D eyeExtent = eyeExtents[i];
        swapchainInfo.width = eyeExtent.width;
        swapchainInfo.height = eyeExtent.height;
        swapchainInfo.faceCount = 1;
        swapchainInfo.arraySize = wantStereoArray ? 2u : 1u;
        swapchainInfo.mipCount = 1;

        XrSwapchain swapchain = XR_NULL_HANDLE;
        XrResult created = xrCreateSwapchain(m_session, &swapchainInfo, &swapchain);
        if (liveCapture && (created == XR_ERROR_FEATURE_UNSUPPORTED ||
                            created == XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED)) {
            swapchainInfo.usageFlags &= ~XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT;
            created = xrCreateSwapchain(m_session, &swapchainInfo, &swapchain);
        }
        requireXr(created, "xrCreateSwapchain");
        m_swapchains[i].handle = swapchain;
        m_swapchains[i].width = swapchainInfo.width;
        m_swapchains[i].height = swapchainInfo.height;
        m_swapchains[i].transferSource =
            (swapchainInfo.usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT) != 0;
        if (profile) profile->apply(m_swapchains[i].handle);
        m_presentationExtent.width = std::max(m_presentationExtent.width, swapchainInfo.width);
        m_presentationExtent.height = std::max(m_presentationExtent.height, swapchainInfo.height);

        initializeEyeImages(m_swapchains[i], fixedFoveation.has_value(), wantStereoArray);
    }
    m_views.resize(viewCount, {XR_TYPE_VIEW});
    if (fixedFoveation) {
        m_fixedFoveationState = XRFixedFoveationState{
            *fixedFoveation, fixedFoveation->level, fixedFoveation->dynamic};
    }
    // Publish the presentation generation last: a non-zero generation means
    // every eye swapchain and Vulkan image view above is ready as one family.
    if (m_generation != UINT64_MAX) ++m_generation;
    initializationRollback.commit();
#else
    (void)queueFamilyIndex;
    (void)queueIndex;
#endif
}

#ifdef MGFX_ENABLE_XR
void XRSwapchain::initializeEyeImages(EyeSwapchain& eye, bool density, bool stereoArray) {
    constexpr uint32_t kMaxImages = 64;
    constexpr unsigned kMaxAttempts = 3;
    for (unsigned attempt = 0; attempt < kMaxAttempts; ++attempt) {
        uint32_t capacity = 0;
        requireXr(xrEnumerateSwapchainImages(eye.handle, 0, &capacity, nullptr),
                  "xrEnumerateSwapchainImages(count)");
        if (capacity == 0 || capacity > kMaxImages) {
            throw std::runtime_error("XRSwapchain image count is outside the bounded owner capacity");
        }
        std::vector<XrSwapchainImageVulkanKHR> colors(capacity, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR});
        std::vector<XrSwapchainImageFoveationVulkanFB> maps(
            density ? capacity : 0, {XR_TYPE_SWAPCHAIN_IMAGE_FOVEATION_VULKAN_FB});
        // Final sizing precedes pointer wiring. No view owns this output chain.
        if (density) {
            for (uint32_t j = 0; j < capacity; ++j) colors[j].next = &maps[j];
        }
        uint32_t count = 0;
        const XrResult result = xrEnumerateSwapchainImages(eye.handle, capacity, &count,
            reinterpret_cast<XrSwapchainImageBaseHeader*>(colors.data()));
        if (result == XR_ERROR_SIZE_INSUFFICIENT) continue;
        requireXr(result, "xrEnumerateSwapchainImages(values)");
        if (count == 0 || count > capacity) {
            throw std::runtime_error("XRSwapchain returned an inconsistent image count");
        }
        colors.resize(count);
        for (auto& color : colors) color.next = nullptr; // Detach temporary map storage.
        eye.images = std::move(colors);
        eye.imageViews.resize(count, VK_NULL_HANDLE);
        if (stereoArray) {
            eye.rightLayerImageViews.resize(count, VK_NULL_HANDLE);
            eye.arrayImageViews.resize(count, VK_NULL_HANDLE);
        }
        if (density) eye.densityImages.resize(count);
        const auto& caps = m_device.fragmentDensityMapCapabilities();
        for (uint32_t j = 0; j < count; ++j) {
            const VkImage color = eye.images[j].image;
            if (color == VK_NULL_HANDLE) throw std::runtime_error("XRSwapchain returned a null color image");
            VkImageViewCreateInfo viewInfo{};
            viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            viewInfo.image = color;
            viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
            viewInfo.format = m_colorFormat;
            // Zero component swizzles are VK_COMPONENT_SWIZZLE_IDENTITY.
            viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            VkImageView colorView = VK_NULL_HANDLE;
            VK_CHECK(vkCreateImageView(m_vkDevice, &viewInfo, nullptr, &colorView));
            eye.imageViews[j] = colorView;
            if (stereoArray) {
                VkImageViewCreateInfo rightViewInfo = viewInfo;
                rightViewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 1, 1};
                VkImageView rightView = VK_NULL_HANDLE;
                VK_CHECK(vkCreateImageView(m_vkDevice, &rightViewInfo, nullptr, &rightView));
                eye.rightLayerImageViews[j] = rightView;

                VkImageViewCreateInfo arrayViewInfo = viewInfo;
                arrayViewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
                arrayViewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2};
                VkImageView arrayView = VK_NULL_HANDLE;
                VK_CHECK(vkCreateImageView(m_vkDevice, &arrayViewInfo, nullptr, &arrayView));
                eye.arrayImageViews[j] = arrayView;
            }
            if (!density) continue;

            const auto& map = maps[j];
            // Widen multiplication before coverage checks. This is a physical
            // extent envelope, not a claim about density texel contents/layout.
            if (map.image == VK_NULL_HANDLE || map.image == color ||
                map.width == 0 || map.height == 0 || !caps.queried ||
                caps.mapImageQueryResult != VK_SUCCESS ||
                map.width > caps.maxMapImageExtent.width || map.height > caps.maxMapImageExtent.height ||
                uint64_t(map.width) * caps.maxTexelSize.width < eye.width ||
                uint64_t(map.height) * caps.maxTexelSize.height < eye.height) {
                throw FragmentDensityUnavailable(FragmentDensityUnavailableReason::FoveationResourcesUnavailable,
                    "XR density map is null, incompatible or cannot cover its paired color image");
            }
            auto& owned = eye.densityImages[j];
            owned.image = map.image;
            owned.extent = {map.width, map.height};
            VkImageViewUsageCreateInfo usage{};
            usage.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO;
            usage.usage = VK_IMAGE_USAGE_FRAGMENT_DENSITY_MAP_BIT_EXT;
            VkImageViewCreateInfo densityViewInfo{};
            densityViewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            densityViewInfo.pNext = &usage;
            densityViewInfo.flags = VK_IMAGE_VIEW_CREATE_FRAGMENT_DENSITY_MAP_DEFERRED_BIT_EXT;
            densityViewInfo.image = map.image;
            densityViewInfo.viewType = stereoArray ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
            // Explicit upstream format contract, not a format returned by XR.
            densityViewInfo.format = VK_FORMAT_R8G8_UNORM;
            densityViewInfo.subresourceRange = {
                VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, stereoArray ? 2u : 1u};
            VkImageView densityView = VK_NULL_HANDLE;
            VK_CHECK(vkCreateImageView(m_vkDevice, &densityViewInfo, nullptr, &densityView));
            owned.view = densityView;
        }
        return;
    }
    throw std::runtime_error("XRSwapchain image enumeration did not stabilize");
}
#endif

std::optional<XRAcquiredDensityMap> XRSwapchain::acquiredDensityMap(uint32_t eyeIndex) const noexcept {
#ifdef MGFX_ENABLE_XR
    if (m_generation == 0 || !m_fixedFoveationState || !m_frameReceipt.frameBegun ||
        m_frameReceipt.failed() || eyeIndex >= m_logicalViewCount) return std::nullopt;
    const uint32_t swapchainIndex = m_stereoArraySwapchain ? 0u : eyeIndex;
    if (swapchainIndex >= m_swapchains.size()) return std::nullopt;
    const auto& eye = m_swapchains[swapchainIndex];
    if (eye.imageState != EyeSwapchain::ImageState::Waited ||
        eye.acquiredIndex >= eye.images.size() || eye.acquiredIndex >= eye.densityImages.size()) {
        return std::nullopt;
    }
    const auto& map = eye.densityImages[eye.acquiredIndex];
    return XRAcquiredDensityMap{eye.images[eye.acquiredIndex].image, map.image, map.view,
        map.extent, eyeIndex, eye.acquiredIndex, m_generation};
#else
    (void)eyeIndex;
    return std::nullopt;
#endif
}

#ifdef MGFX_ENABLE_XR
void XRSwapchain::requestDisplayRefreshAfterBegin() {
    if (m_displayRefreshFacts.requestedHz == 0.0f) return;
    auto& facts = m_displayRefreshFacts;
    facts.requestAccepted = false;
    facts.requestStatus = XRDisplayRefreshRequestStatus::Pending;
    facts.nativeResult.reset();
    facts.observationResult.reset();
    facts.effectiveHz.reset();
    std::uint32_t count = 0;
    XrResult result = m_enumerateDisplayRefreshRates(m_session, 0, &count, nullptr);
    if (XR_FAILED(result)) {
        facts.requestStatus = XRDisplayRefreshRequestStatus::EnumerationFailed;
        facts.nativeResult = static_cast<std::int32_t>(result);
        throwXr("xrEnumerateDisplayRefreshRatesFB(count)", result);
    }
    if (result != XR_SUCCESS) {
        facts.requestStatus = XRDisplayRefreshRequestStatus::EnumerationFailed;
        facts.nativeResult = static_cast<std::int32_t>(result);
        throw XRRequirementUnavailable("OpenXR refresh enumeration interrupted by session state");
    }
    if (count == 0 || count > kMaxXRDisplayRefreshRates) {
        facts.requestStatus = XRDisplayRefreshRequestStatus::EnumerationFailed;
        throw XRRequirementUnavailable("OpenXR refresh-rate enumeration outside bounded capacity");
    }
    std::array<float, kMaxXRDisplayRefreshRates> rates{};
    const std::uint32_t capacity = count;
    result = m_enumerateDisplayRefreshRates(m_session, capacity, &count, rates.data());
    if (XR_FAILED(result)) {
        facts.requestStatus = XRDisplayRefreshRequestStatus::EnumerationFailed;
        facts.nativeResult = static_cast<std::int32_t>(result);
        throwXr("xrEnumerateDisplayRefreshRatesFB(values)", result);
    }
    if (result != XR_SUCCESS) {
        facts.requestStatus = XRDisplayRefreshRequestStatus::EnumerationFailed;
        facts.nativeResult = static_cast<std::int32_t>(result);
        throw XRRequirementUnavailable("OpenXR refresh enumeration interrupted by session state");
    }
    if (count > capacity || !containsXRDisplayRefreshRate(std::span<const float>(rates.data(), count), facts.requestedHz)) {
        facts.requestStatus = XRDisplayRefreshRequestStatus::Unsupported;
        throw XRRequirementUnavailable("requested OpenXR display refresh rate is unavailable or invalid");
    }
    result = m_requestDisplayRefreshRate(m_session, facts.requestedHz);
    facts.nativeResult = static_cast<std::int32_t>(result);
    if (XR_FAILED(result)) {
        facts.requestStatus = XRDisplayRefreshRequestStatus::RequestFailed;
        throwXr("xrRequestDisplayRefreshRateFB", result);
    }
    if (result != XR_SUCCESS) {
        facts.requestStatus = XRDisplayRefreshRequestStatus::RequestFailed;
        throw XRRequirementUnavailable("OpenXR refresh request did not complete successfully");
    }
    facts.requestAccepted = true;
    facts.requestStatus = XRDisplayRefreshRequestStatus::Accepted;
    float effective = 0.0f;
    result = m_getDisplayRefreshRate(m_session, &effective);
    facts.observationResult = static_cast<std::int32_t>(result);
    if (result == XR_SUCCESS && validXRObservedRefreshRate(effective)) facts.effectiveHz = effective;
}
#endif

void XRSwapchain::pollEvents() {
#ifdef MGFX_ENABLE_XR
    if (!m_xrContext.isValid() || m_session == XR_NULL_HANDLE) return;

    XrEventDataBuffer eventData{XR_TYPE_EVENT_DATA_BUFFER};
    for (;;) {
        const XrResult pollResult =
            xrPollEvent(m_xrContext.getInstance(), &eventData);
        if (pollResult == XR_EVENT_UNAVAILABLE) break;
        if (XR_FAILED(pollResult)) {
            recordFrameFailure(
                XRFrameStage::PollEvents, static_cast<int32_t>(pollResult));
            m_sessionRunning = false;
            break;
        }

        if (m_displayRefreshFacts.extensionEnabled && m_sessionRunning && eventData.type == XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB) {
            const auto& change = *reinterpret_cast<const XrEventDataDisplayRefreshRateChangedFB*>(&eventData);
            if (validXRObservedRefreshRate(change.toDisplayRefreshRate))
                m_displayRefreshFacts.effectiveHz = change.toDisplayRefreshRate;
            else
                m_displayRefreshFacts.effectiveHz.reset();
        } else if (eventData.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
            const auto& change =
                *reinterpret_cast<const XrEventDataReferenceSpaceChangePending*>(&eventData);
            // Both canonical tracking and stereo views use this session's LOCAL
            // space. Other sessions/types cannot change that acquisition origin.
            // poseValid is not required: an unknown transform still breaks
            // continuity, and raw poses must not be rewritten to hide the jump.
            if (change.session == m_session &&
                change.referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL) {
                m_referenceSpaceContinuity.schedule(
                    static_cast<std::int64_t>(change.changeTime));
            }
        } else if (eventData.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            const auto* sessionState =
                reinterpret_cast<const XrEventDataSessionStateChanged*>(&eventData);
            switch (sessionState->state) {
                case XR_SESSION_STATE_READY: {
                    if (!m_sessionRunning) {
                        XrSessionBeginInfo beginInfo{XR_TYPE_SESSION_BEGIN_INFO};
                        beginInfo.primaryViewConfigurationType =
                            XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                        const XrResult beginResult =
                            xrBeginSession(m_session, &beginInfo);
                        if (XR_SUCCEEDED(beginResult)) {
                            m_sessionRunning = true;
                            requestDisplayRefreshAfterBegin();
                        } else {
                            recordFrameFailure(
                                XRFrameStage::BeginSession,
                                static_cast<int32_t>(beginResult));
                        }
                    }
                    break;
                }
                case XR_SESSION_STATE_STOPPING: {
                    if (m_sessionRunning) {
                        m_sessionRunning = false;
                        m_displayRefreshFacts.effectiveHz.reset();
                        m_displayRefreshFacts.requestAccepted = false;
                        if (m_displayRefreshFacts.extensionEnabled)
                            m_displayRefreshFacts.requestStatus = XRDisplayRefreshRequestStatus::Pending;
                        const XrResult endResult = xrEndSession(m_session);
                        if (XR_FAILED(endResult)) {
                            recordFrameFailure(
                                XRFrameStage::EndSession,
                                static_cast<int32_t>(endResult));
                        }
                    }
                    break;
                }
                case XR_SESSION_STATE_EXITING:
                case XR_SESSION_STATE_LOSS_PENDING:
                    m_sessionRunning = false;
                    m_displayRefreshFacts.effectiveHz.reset();
                    m_displayRefreshFacts.requestAccepted = false;
                    if (m_displayRefreshFacts.extensionEnabled)
                        m_displayRefreshFacts.requestStatus = XRDisplayRefreshRequestStatus::Pending;
                    if (!m_frameReceipt.failed()) {
                        m_frameReceipt = {};
                        m_frameReceipt.disposition = XRFrameDisposition::SessionEnded;
                    }
                    break;
                default:
                    break;
            }
        }

        eventData = {XR_TYPE_EVENT_DATA_BUFFER};
    }
#endif
}

bool XRSwapchain::shouldRender() const {
#ifdef MGFX_ENABLE_XR
    return m_sessionRunning && m_frameReceipt.frameBegun &&
           (m_frameReceipt.shouldRender || m_diagnosticTest) && !m_frameReceipt.failed();
#else
    return false;
#endif
}

const XRFrameReceipt& XRSwapchain::prepareFrame() {
#ifdef MGFX_ENABLE_XR
    // An application host may prepare before its durable session step. The
    // renderer later calls this again; never advance the OpenXR frame twice.
    if (m_frameReceipt.frameBegun) return m_frameReceipt;
    if (!ensureImagesSettled()) return m_frameReceipt;

    m_frameReceipt = {};
    m_actionsSyncedForFrame = false;
    m_cachedTrackingSample = {};
    m_cachedTrackingResult = {};

    pollEvents();
    if (m_frameReceipt.failed() || m_frameReceipt.sessionEnded() ||
        !m_sessionRunning) {
        return m_frameReceipt;
    }

    waitFrame();
    if (m_frameReceipt.failed()) return m_frameReceipt;
    beginFrame();
#endif
    return m_frameReceipt;
}

void XRSwapchain::waitFrame() {
#ifdef MGFX_ENABLE_XR
    if (m_session == XR_NULL_HANDLE || !m_sessionRunning ||
        m_frameReceipt.frameBegun) {
        return;
    }
    if (!ensureImagesSettled()) return;

    // Direct low-level callers also receive a fresh per-frame receipt.
    m_frameReceipt = {};
    m_actionsSyncedForFrame = false;
    m_cachedTrackingSample = {};
    m_cachedTrackingResult = {};
    for (auto& eye : m_swapchains) {
        eye.imageState = EyeSwapchain::ImageState::Available;
        eye.stereoAcquiredMask = 0;
        eye.stereoWaitedMask = 0;
        eye.stereoReleasedMask = 0;
    }

    XrFrameWaitInfo waitInfo{XR_TYPE_FRAME_WAIT_INFO};
    if (m_frameTraceEnabled) m_frameReceipt.callTiming.waitBegin = frameCpuTimeNs();
    const XrResult result = xrWaitFrame(m_session, &waitInfo, &m_frameState);
    if (m_frameTraceEnabled) m_frameReceipt.callTiming.waitEnd = frameCpuTimeNs();
    if (XR_FAILED(result)) {
        recordFrameFailure(XRFrameStage::WaitFrame, static_cast<int32_t>(result));
        return;
    }
    m_frameReceipt.predictedDisplayTime =
        static_cast<int64_t>(m_frameState.predictedDisplayTime);
    m_frameReceipt.predictedDisplayPeriod =
        static_cast<int64_t>(m_frameState.predictedDisplayPeriod);
    m_frameReceipt.shouldRender = m_frameState.shouldRender == XR_TRUE;
#endif
}

void XRSwapchain::beginFrame() {
#ifdef MGFX_ENABLE_XR
    if (m_session == XR_NULL_HANDLE || !m_sessionRunning ||
        m_frameReceipt.frameBegun || m_frameReceipt.failed()) {
        return;
    }
    if (!ensureImagesSettled()) return;

    XrFrameBeginInfo beginInfo{XR_TYPE_FRAME_BEGIN_INFO};
    if (m_frameTraceEnabled) m_frameReceipt.callTiming.beginBegin = frameCpuTimeNs();
    const XrResult result = xrBeginFrame(m_session, &beginInfo);
    if (m_frameTraceEnabled) m_frameReceipt.callTiming.beginEnd = frameCpuTimeNs();
    if (XR_FAILED(result)) {
        recordFrameFailure(XRFrameStage::BeginFrame, static_cast<int32_t>(result));
        return;
    }
    m_frameReceipt.frameBegun = true;
    m_frameReceipt.disposition = XRFrameDisposition::Begun;
#endif
}

void XRSwapchain::endFrame() noexcept {
#ifdef MGFX_ENABLE_XR
    if (m_session == XR_NULL_HANDLE || !m_frameReceipt.frameBegun) return;

    // Synthetic views are render-only evidence. Never publish a synthetic head
    // pose to the physical compositor, even when its visibility flag is true.
    const bool submitProjection = !m_diagnosticTest && m_frameReceipt.projectionReady();
    std::array<XrCompositionLayerProjectionView, 2> projectionViews{};
    XrCompositionLayerProjection projectionLayer{};
    const XrCompositionLayerBaseHeader* layers[1]{};

    if (submitProjection) {
        const uint32_t projectionViewCount =
            std::min<uint32_t>(m_frameReceipt.locatedViewCount, projectionViews.size());
        for (uint32_t i = 0; i < projectionViewCount; ++i) {
            const auto& eye = m_stereoArraySwapchain ? m_swapchains[0] : m_swapchains[i];
            projectionViews[i].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
            projectionViews[i].pose = m_views[i].pose;
            projectionViews[i].fov = m_views[i].fov;
            projectionViews[i].subImage.swapchain = eye.handle;
            projectionViews[i].subImage.imageRect.offset = {0, 0};
            projectionViews[i].subImage.imageRect.extent = {
                static_cast<int32_t>(eye.width),
                static_cast<int32_t>(eye.height),
            };
            projectionViews[i].subImage.imageArrayIndex = m_stereoArraySwapchain ? i : 0u;
        }

        projectionLayer.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION;
        projectionLayer.space = m_appSpace;
        projectionLayer.viewCount = projectionViewCount;
        projectionLayer.views = projectionViews.data();
        layers[0] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(
            &projectionLayer);
    }

    XrFrameEndInfo endInfo{XR_TYPE_FRAME_END_INFO};
    endInfo.displayTime = m_frameState.predictedDisplayTime;
    endInfo.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    endInfo.layerCount = submitProjection ? 1u : 0u;
    endInfo.layers = submitProjection ? layers : nullptr;

    if (m_frameTraceEnabled) m_frameReceipt.callTiming.endBegin = frameCpuTimeNs();
    const XrResult result = xrEndFrame(m_session, &endInfo);
    if (m_frameTraceEnabled) m_frameReceipt.callTiming.endEnd = frameCpuTimeNs();
    m_frameReceipt.frameBegun = false;
    m_actionsSyncedForFrame = false;
    if (XR_FAILED(result)) {
        recordFrameFailure(XRFrameStage::EndFrame, static_cast<int32_t>(result));
        return;
    }
    if (!m_frameReceipt.failed()) {
        m_frameReceipt.projectionSubmitted = submitProjection;
        m_frameReceipt.disposition = submitProjection
            ? XRFrameDisposition::Presented
            : XRFrameDisposition::Skipped;
    }
#endif
}

XRTrackingSampleResult XRSwapchain::sampleTracking(XRTrackingSample& out) {
    out = {};
#ifdef MGFX_ENABLE_XR
    if (m_frameReceipt.sessionEnded()) {
        return {XRTrackingSampleStatus::SessionEnded,
                XRTrackingSampleStage::None, 0};
    }
    if (!m_sessionRunning || m_session == XR_NULL_HANDLE) {
        return {XRTrackingSampleStatus::TemporarilyUnavailable,
                XRTrackingSampleStage::None, 0};
    }
    if (!m_frameReceipt.frameBegun) {
        if (m_frameReceipt.failed()) {
            const XRTrackingSampleStage stage =
                frameStageToTrackingStage(m_frameReceipt.failureStage);
            if (stage != XRTrackingSampleStage::None) {
                return {XRTrackingSampleStatus::Failure, stage,
                        m_frameReceipt.nativeResult};
            }
        }
        return {XRTrackingSampleStatus::TemporarilyUnavailable,
                XRTrackingSampleStage::None, 0};
    }

    const XRTrackingSampleResult synced = syncActionsForCurrentFrame();
    if (!synced.sampled()) return synced;

    XRTrackingSample sample{};
    sample.sourceTimestamp =
        static_cast<std::int64_t>(m_frameState.predictedDisplayTime);

    XrSpaceLocation headLocation{XR_TYPE_SPACE_LOCATION};
    const XrResult headResult = xrLocateSpace(
        m_viewSpace, m_appSpace, m_frameState.predictedDisplayTime,
        &headLocation);
    if (XR_FAILED(headResult)) {
        return trackingFailure(XRTrackingSampleStage::LocateHead, headResult);
    }
    sample.head.tracked = isFullyTrackedSpacePose(headLocation.locationFlags);
    if (sample.head.tracked) copyPose(headLocation.pose, sample.head);

    XRTrackingSampleResult left = readController(0, sample.left);
    if (!left.sampled()) return left;
    XRTrackingSampleResult right = readController(1, sample.right);
    if (!right.sampled()) return right;

    // An announced future recenter must not reset history on an earlier pose.
    // Failed reads leave pending boundaries for the next successful sample.
    m_referenceSpaceContinuity.observe(sample.sourceTimestamp);
    out = sample;
    m_cachedTrackingSample = sample;
    m_cachedTrackingResult = {
        XRTrackingSampleStatus::Sampled,
        XRTrackingSampleStage::None,
        0,
    };
    return m_cachedTrackingResult;
#else
    return {XRTrackingSampleStatus::TemporarilyUnavailable,
            XRTrackingSampleStage::None, 0};
#endif
}

std::optional<uint32_t> XRSwapchain::acquireImage(uint32_t eyeIndex) {
#ifdef MGFX_ENABLE_XR
    if (m_session == XR_NULL_HANDLE || !m_frameReceipt.frameBegun || m_frameReceipt.failed()) {
        return std::nullopt;
    }
    if (m_stereoArraySwapchain) {
        if (eyeIndex >= m_logicalViewCount || m_swapchains.empty()) {
            return std::nullopt;
        }
        const std::uint8_t bit = static_cast<std::uint8_t>(1u << eyeIndex);
        auto& eye = m_swapchains[0];
        if ((eye.stereoAcquiredMask & bit) != 0) {
            recordFrameFailure(XRFrameStage::AcquireImage, XR_ERROR_CALL_ORDER_INVALID);
            return std::nullopt;
        }
        if (eye.stereoAcquiredMask == 0) {
            if (eye.imageState != EyeSwapchain::ImageState::Available) {
                recordFrameFailure(XRFrameStage::AcquireImage, XR_ERROR_CALL_ORDER_INVALID);
                return std::nullopt;
            }
            uint32_t imageIndex = 0;
            XrSwapchainImageAcquireInfo acquireInfo{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
            const XrResult result = xrAcquireSwapchainImage(eye.handle, &acquireInfo, &imageIndex);
            if (XR_FAILED(result)) {
                recordFrameFailure(XRFrameStage::AcquireImage, static_cast<int32_t>(result));
                return std::nullopt;
            }
            eye.acquiredIndex = imageIndex;
            eye.imageState = EyeSwapchain::ImageState::Acquired;
        } else if (eye.imageState != EyeSwapchain::ImageState::Acquired &&
                   eye.imageState != EyeSwapchain::ImageState::Waited) {
            recordFrameFailure(XRFrameStage::AcquireImage, XR_ERROR_CALL_ORDER_INVALID);
            return std::nullopt;
        }
        eye.stereoAcquiredMask |= bit;
        ++m_frameReceipt.acquiredImageCount;
        return eye.acquiredIndex;
    }
    if (eyeIndex >= m_swapchains.size()) {
        return std::nullopt;
    }
    auto& eye = m_swapchains[eyeIndex];
    if (eye.imageState != EyeSwapchain::ImageState::Available) {
        recordFrameFailure(XRFrameStage::AcquireImage, XR_ERROR_CALL_ORDER_INVALID);
        return std::nullopt;
    }

    uint32_t imageIndex = 0;
    XrSwapchainImageAcquireInfo acquireInfo{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    const XrResult result = xrAcquireSwapchainImage(
        eye.handle, &acquireInfo, &imageIndex);
    if (XR_FAILED(result)) {
        recordFrameFailure(XRFrameStage::AcquireImage, static_cast<int32_t>(result));
        return std::nullopt;
    }
    eye.acquiredIndex = imageIndex;
    eye.imageState = EyeSwapchain::ImageState::Acquired;
    ++m_frameReceipt.acquiredImageCount;
    return imageIndex;
#else
    (void)eyeIndex;
    return std::nullopt;
#endif
}

bool XRSwapchain::waitImage(uint32_t eyeIndex) {
#ifdef MGFX_ENABLE_XR
    if (m_session == XR_NULL_HANDLE || !m_frameReceipt.frameBegun || m_frameReceipt.failed()) {
        return false;
    }
    constexpr XrDuration kImageWaitTimeout = 16'000'000;  // 16 ms
    if (m_stereoArraySwapchain) {
        if (eyeIndex >= m_logicalViewCount || m_swapchains.empty()) {
            return false;
        }
        const std::uint8_t bit = static_cast<std::uint8_t>(1u << eyeIndex);
        auto& eye = m_swapchains[0];
        if ((eye.stereoAcquiredMask & bit) == 0 || (eye.stereoWaitedMask & bit) != 0) {
            recordFrameFailure(XRFrameStage::WaitImage, XR_ERROR_CALL_ORDER_INVALID);
            return false;
        }
        if (eye.imageState == EyeSwapchain::ImageState::Acquired) {
            XrSwapchainImageWaitInfo waitInfo{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
            waitInfo.timeout = kImageWaitTimeout;
            const XrResult result = xrWaitSwapchainImage(eye.handle, &waitInfo);
            if (result == XR_TIMEOUT_EXPIRED || XR_FAILED(result)) {
                recordFrameFailure(XRFrameStage::WaitImage, static_cast<int32_t>(result));
                return false;
            }
            eye.imageState = EyeSwapchain::ImageState::Waited;
        } else if (eye.imageState != EyeSwapchain::ImageState::Waited) {
            recordFrameFailure(XRFrameStage::WaitImage, XR_ERROR_CALL_ORDER_INVALID);
            return false;
        }
        eye.stereoWaitedMask |= bit;
        ++m_frameReceipt.waitedImageCount;
        return true;
    }
    if (eyeIndex >= m_swapchains.size()) {
        return false;
    }
    auto& eye = m_swapchains[eyeIndex];
    if (eye.imageState != EyeSwapchain::ImageState::Acquired) {
        recordFrameFailure(XRFrameStage::WaitImage, XR_ERROR_CALL_ORDER_INVALID);
        return false;
    }

    // This is a requested budget, not a hard wall-clock bound. A timeout leaves
    // the image acquired and unready; the host must reconstruct its native
    // presentation island rather than rendering, releasing or forgetting it.
    XrSwapchainImageWaitInfo waitInfo{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    waitInfo.timeout = kImageWaitTimeout;
    const XrResult result = xrWaitSwapchainImage(eye.handle, &waitInfo);
    if (result == XR_TIMEOUT_EXPIRED || XR_FAILED(result)) {
        recordFrameFailure(XRFrameStage::WaitImage, static_cast<int32_t>(result));
        return false;
    }
    eye.imageState = EyeSwapchain::ImageState::Waited;
    ++m_frameReceipt.waitedImageCount;
    return true;
#else
    (void)eyeIndex;
    return false;
#endif
}

void XRSwapchain::releaseImage(uint32_t eyeIndex) noexcept {
#ifdef MGFX_ENABLE_XR
    if (m_session == XR_NULL_HANDLE) return;
    if (m_stereoArraySwapchain) {
        if (eyeIndex >= m_logicalViewCount || m_swapchains.empty()) return;
        const std::uint8_t bit = static_cast<std::uint8_t>(1u << eyeIndex);
        auto& eye = m_swapchains[0];
        if (eye.imageState == EyeSwapchain::ImageState::Acquired) {
            recordFrameFailure(XRFrameStage::ReleaseImage, XR_ERROR_CALL_ORDER_INVALID);
            return;
        }
        if ((eye.stereoWaitedMask & bit) == 0 || (eye.stereoReleasedMask & bit) != 0) return;
        eye.stereoReleasedMask |= bit;
        if (eye.stereoReleasedMask == eye.stereoWaitedMask) {
            if (eye.imageState != EyeSwapchain::ImageState::Waited) return;
            XrSwapchainImageReleaseInfo releaseInfo{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
            const XrResult result = xrReleaseSwapchainImage(eye.handle, &releaseInfo);
            if (XR_FAILED(result)) {
                eye.imageState = EyeSwapchain::ImageState::ReleaseFailed;
                recordFrameFailure(XRFrameStage::ReleaseImage, static_cast<int32_t>(result));
                return;
            }
            eye.imageState = EyeSwapchain::ImageState::Released;
        }
        ++m_frameReceipt.releasedImageCount;
        return;
    }
    if (eyeIndex >= m_swapchains.size()) return;
    auto& eye = m_swapchains[eyeIndex];
    if (eye.imageState == EyeSwapchain::ImageState::Acquired) {
        // Even exceptional cleanup cannot release an image whose wait failed.
        recordFrameFailure(XRFrameStage::ReleaseImage, XR_ERROR_CALL_ORDER_INVALID);
        return;
    }
    if (eye.imageState != EyeSwapchain::ImageState::Waited) return;

    XrSwapchainImageReleaseInfo releaseInfo{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    const XrResult result =
        xrReleaseSwapchainImage(eye.handle, &releaseInfo);
    if (XR_FAILED(result)) {
        eye.imageState = EyeSwapchain::ImageState::ReleaseFailed;
        recordFrameFailure(XRFrameStage::ReleaseImage, static_cast<int32_t>(result));
        return;
    }
    eye.imageState = EyeSwapchain::ImageState::Released;
    ++m_frameReceipt.releasedImageCount;
#else
    (void)eyeIndex;
#endif
}

#ifdef MGFX_ENABLE_XR
bool XRSwapchain::ensureImagesSettled() noexcept {
    for (const auto& eye : m_swapchains) {
        if (eye.imageState == EyeSwapchain::ImageState::Acquired ||
            eye.imageState == EyeSwapchain::ImageState::Waited ||
            eye.imageState == EyeSwapchain::ImageState::ReleaseFailed) {
            const auto stage = eye.imageState == EyeSwapchain::ImageState::Acquired
                ? XRFrameStage::WaitImage : XRFrameStage::ReleaseImage;
            // Preserve the original timeout/native failure before any receipt
            // reset. Restarting would otherwise forget a live native obligation.
            recordFrameFailure(stage, XR_ERROR_CALL_ORDER_INVALID);
            return false;
        }
    }
    return true;
}
#endif

void XRSwapchain::markProjectionSubmissionAccepted(uint32_t imageCount) noexcept {
    if (m_frameReceipt.frameBegun && !m_frameReceipt.failed()) {
        m_frameReceipt.submittedImageCount += imageCount;
    }
}

VkImage XRSwapchain::readbackImage() const noexcept {
#ifdef MGFX_ENABLE_XR
    if (!m_generation || !m_frameReceipt.frameBegun || m_frameReceipt.failed() ||
        m_swapchains.empty()) return VK_NULL_HANDLE;
    const auto& eye = m_swapchains[0];
    if (!eye.transferSource || eye.imageState != EyeSwapchain::ImageState::Waited ||
        eye.acquiredIndex >= eye.images.size()) return VK_NULL_HANDLE;
    return eye.images[eye.acquiredIndex].image;
#else
    return VK_NULL_HANDLE;
#endif
}

bool XRSwapchain::locateViews(std::span<ViewPose> outViews, uint32_t& outCount) {
    outCount = 0;
#ifdef MGFX_ENABLE_XR
    if (m_session == XR_NULL_HANDLE || m_appSpace == XR_NULL_HANDLE ||
        !m_frameReceipt.frameBegun || m_frameReceipt.failed()) {
        return false;
    }

    uint32_t viewCountOutput = 0;
    XRDiagnosticViewRecipe diagnosticRecipe{};
    if (m_diagnosticTest) {
        viewCountOutput = static_cast<uint32_t>(m_views.size());
        diagnosticRecipe = m_diagnosticRecipe;
        if (viewCountOutput != diagnosticRecipe.eyeOffsetsM.size()) return false;
        const float yaw = diagnosticRecipe.yawAtTime(m_diagnosticViewTime);
        const float sy = std::sin(yaw), cy = std::cos(yaw);
        const auto head = diagnosticRecipe.headAtTime(m_diagnosticViewTime);
        const auto orientation = diagnosticRecipe.orientationAtTime(m_diagnosticViewTime);
        for (uint32_t i = 0; i < viewCountOutput; ++i) {
            const float eyeX = diagnosticRecipe.eyeOffsetsM[i];
            m_views[i].pose.orientation = {orientation[0], orientation[1], orientation[2], orientation[3]};
            m_views[i].pose.position = {head[0] + eyeX * cy, head[1], head[2] - eyeX * sy};
            m_views[i].fov = {diagnosticRecipe.fov[0], diagnosticRecipe.fov[1],
                              diagnosticRecipe.fov[2], diagnosticRecipe.fov[3]};
        }
    } else {
        XrViewLocateInfo locateInfo{XR_TYPE_VIEW_LOCATE_INFO};
        locateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        locateInfo.displayTime = m_frameState.predictedDisplayTime;
        locateInfo.space = m_appSpace;
        XrViewState viewState{XR_TYPE_VIEW_STATE};
        const XrResult locateResult = xrLocateViews(
            m_session, &locateInfo, &viewState,
            static_cast<uint32_t>(m_views.size()), &viewCountOutput, m_views.data());
        if (XR_FAILED(locateResult)) {
            recordFrameFailure(XRFrameStage::LocateViews, static_cast<int32_t>(locateResult));
            return false;
        }
        if ((viewState.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) == 0 ||
            (viewState.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) == 0) return false;
    }
    if (viewCountOutput == 0 || viewCountOutput > outViews.size() ||
        viewCountOutput > m_views.size()) return false;

    for (uint32_t i = 0; i < viewCountOutput; ++i) {
        const auto& pose = m_views[i].pose;
        outViews[i].diagnosticRecipe = diagnosticRecipe;
        outViews[i].origin = m_diagnosticTest ? RecordedViewOrigin::SyntheticDiagnostic
                                              : RecordedViewOrigin::LiveOpenXr;
        outViews[i].orientation[0] = pose.orientation.x;
        outViews[i].orientation[1] = pose.orientation.y;
        outViews[i].orientation[2] = pose.orientation.z;
        outViews[i].orientation[3] = pose.orientation.w;
        outViews[i].position[0] = pose.position.x;
        outViews[i].position[1] = pose.position.y;
        outViews[i].position[2] = pose.position.z;

        const auto& fov = m_views[i].fov;
        outViews[i].fov[0] = fov.angleLeft;
        outViews[i].fov[1] = fov.angleRight;
        outViews[i].fov[2] = fov.angleUp;
        outViews[i].fov[3] = fov.angleDown;
    }
    outCount = viewCountOutput;
    m_frameReceipt.locatedViewCount = viewCountOutput;
    return true;
#else
    (void)outViews;
    return false;
#endif
}

bool XRSwapchain::locateViews(std::vector<ViewPose>& outViews) {
#ifdef MGFX_ENABLE_XR
    outViews.resize(m_views.size());
    uint32_t count = 0;
    if (!locateViews(std::span<ViewPose>{outViews}, count)) {
        outViews.clear();
        return false;
    }
    outViews.resize(count);
    return true;
#else
    outViews.clear();
    return false;
#endif
}

uint32_t XRSwapchain::viewCount() const {
#ifdef MGFX_ENABLE_XR
    return m_stereoArraySwapchain ? m_logicalViewCount : static_cast<uint32_t>(m_swapchains.size());
#else
    return 0;
#endif
}

VkImage XRSwapchain::image(uint32_t eyeIndex, uint32_t imageIndex) const {
#ifdef MGFX_ENABLE_XR
    if (m_stereoArraySwapchain) {
        if (eyeIndex < m_logicalViewCount && !m_swapchains.empty() &&
            imageIndex < m_swapchains[0].images.size()) {
            return m_swapchains[0].images[imageIndex].image;
        }
        return VK_NULL_HANDLE;
    }
    if (eyeIndex < m_swapchains.size() &&
        imageIndex < m_swapchains[eyeIndex].images.size()) {
        return m_swapchains[eyeIndex].images[imageIndex].image;
    }
#else
    (void)eyeIndex;
    (void)imageIndex;
#endif
    return VK_NULL_HANDLE;
}

VkImageView XRSwapchain::imageView(uint32_t eyeIndex, uint32_t imageIndex) const {
#ifdef MGFX_ENABLE_XR
    if (m_stereoArraySwapchain) {
        if (eyeIndex < m_logicalViewCount && !m_swapchains.empty()) {
            const auto& views = (eyeIndex == 1u)
                ? m_swapchains[0].rightLayerImageViews
                : m_swapchains[0].imageViews;
            if (imageIndex < views.size()) {
                return views[imageIndex];
            }
        }
        return VK_NULL_HANDLE;
    }
    if (eyeIndex < m_swapchains.size() &&
        imageIndex < m_swapchains[eyeIndex].imageViews.size()) {
        return m_swapchains[eyeIndex].imageViews[imageIndex];
    }
#else
    (void)eyeIndex;
    (void)imageIndex;
#endif
    return VK_NULL_HANDLE;
}

VkImageView XRSwapchain::stereoArrayImageView(uint32_t imageIndex) const noexcept {
#ifdef MGFX_ENABLE_XR
    if (m_stereoArraySwapchain && !m_swapchains.empty() &&
        imageIndex < m_swapchains[0].arrayImageViews.size()) {
        return m_swapchains[0].arrayImageViews[imageIndex];
    }
#else
    (void)imageIndex;
#endif
    return VK_NULL_HANDLE;
}

VkExtent2D XRSwapchain::extent(uint32_t eyeIndex) const {
#ifdef MGFX_ENABLE_XR
    if (m_stereoArraySwapchain) {
        if (eyeIndex < m_logicalViewCount && !m_swapchains.empty()) {
            return {m_swapchains[0].width, m_swapchains[0].height};
        }
        return {0, 0};
    }
    if (eyeIndex < m_swapchains.size()) {
        return {m_swapchains[eyeIndex].width, m_swapchains[eyeIndex].height};
    }
#else
    (void)eyeIndex;
#endif
    return {0, 0};
}

void XRSwapchain::initializeActions() {
#ifdef MGFX_ENABLE_XR
    const XrInstance instance = m_xrContext.getInstance();

    auto path = [&](const char* value) {
        XrPath result = XR_NULL_PATH;
        requireXr(xrStringToPath(instance, value, &result), value);
        return result;
    };

    m_leftHandPath = path("/user/hand/left");
    m_rightHandPath = path("/user/hand/right");
    const XrPath subactionPaths[2] = {m_leftHandPath, m_rightHandPath};

    XrActionSetCreateInfo actionSetInfo{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::snprintf(actionSetInfo.actionSetName,
                  sizeof(actionSetInfo.actionSetName), "mdojo_gameplay");
    std::snprintf(actionSetInfo.localizedActionSetName,
                  sizeof(actionSetInfo.localizedActionSetName), "mDojo Gameplay");
    requireXr(xrCreateActionSet(instance, &actionSetInfo, &m_actionSet),
              "xrCreateActionSet");

    auto makeAction = [&](const char* name, const char* localized,
                          XrActionType type, XrAction& out) {
        XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
        info.actionType = type;
        std::snprintf(info.actionName, sizeof(info.actionName), "%s", name);
        std::snprintf(info.localizedActionName,
                      sizeof(info.localizedActionName), "%s", localized);
        info.countSubactionPaths = 2;
        info.subactionPaths = subactionPaths;
        requireXr(xrCreateAction(m_actionSet, &info, &out), name);
    };

    makeAction("hand_pose", "Hand Pose", XR_ACTION_TYPE_POSE_INPUT, m_poseAction);
    makeAction("trigger", "Trigger", XR_ACTION_TYPE_FLOAT_INPUT, m_triggerAction);
    makeAction("grip", "Grip", XR_ACTION_TYPE_FLOAT_INPUT, m_gripAction);
    makeAction("thumbstick", "Thumbstick", XR_ACTION_TYPE_VECTOR2F_INPUT,
               m_thumbstickAction);
    makeAction("primary", "Primary", XR_ACTION_TYPE_BOOLEAN_INPUT,
               m_primaryAction);
    makeAction("secondary", "Secondary", XR_ACTION_TYPE_BOOLEAN_INPUT,
               m_secondaryAction);
    makeAction("menu", "Menu", XR_ACTION_TYPE_BOOLEAN_INPUT, m_menuAction);
    makeAction("haptic", "Haptic", XR_ACTION_TYPE_VIBRATION_OUTPUT,
               m_hapticAction);

    auto suggest = [&](const char* profile,
                       const std::vector<XrActionSuggestedBinding>& bindings) {
        XrInteractionProfileSuggestedBinding suggested{
            XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        suggested.interactionProfile = path(profile);
        suggested.suggestedBindings = bindings.data();
        suggested.countSuggestedBindings =
            static_cast<uint32_t>(bindings.size());
        const XrResult result =
            xrSuggestInteractionProfileBindings(instance, &suggested);
        if (XR_FAILED(result)) {
            // Binding suggestions are capability-dependent. Action creation is
            // mandatory; one unsupported profile is not a reason to reject an
            // otherwise valid session if another profile can bind the set.
            std::fprintf(stderr,
                         "[mgfx::xr] binding profile %s unavailable (%d)\n",
                         profile, static_cast<int>(result));
        }
    };

    // Quest/Oculus Touch: mirror the application's tracking-only channel set
    // so switching from headless to graphics-backed XR does not change input
    // meaning or guided-calibration button semantics.
    suggest("/interaction_profiles/oculus/touch_controller", {
        {m_poseAction, path("/user/hand/left/input/grip/pose")},
        {m_poseAction, path("/user/hand/right/input/grip/pose")},
        {m_triggerAction, path("/user/hand/left/input/trigger/value")},
        {m_triggerAction, path("/user/hand/right/input/trigger/value")},
        {m_gripAction, path("/user/hand/left/input/squeeze/value")},
        {m_gripAction, path("/user/hand/right/input/squeeze/value")},
        {m_thumbstickAction, path("/user/hand/left/input/thumbstick")},
        {m_thumbstickAction, path("/user/hand/right/input/thumbstick")},
        {m_primaryAction, path("/user/hand/left/input/x/click")},
        {m_primaryAction, path("/user/hand/right/input/a/click")},
        {m_secondaryAction, path("/user/hand/left/input/y/click")},
        {m_secondaryAction, path("/user/hand/right/input/b/click")},
        {m_menuAction, path("/user/hand/left/input/menu/click")},
        {m_hapticAction, path("/user/hand/left/output/haptic")},
        {m_hapticAction, path("/user/hand/right/output/haptic")},
    });

    // Khronos simple controller: bounded fallback. Missing grip/thumbstick/
    // secondary actions correctly remain inactive/unavailable in the sample.
    suggest("/interaction_profiles/khr/simple_controller", {
        {m_poseAction, path("/user/hand/left/input/grip/pose")},
        {m_poseAction, path("/user/hand/right/input/grip/pose")},
        {m_triggerAction, path("/user/hand/left/input/select/click")},
        {m_triggerAction, path("/user/hand/right/input/select/click")},
        {m_menuAction, path("/user/hand/left/input/menu/click")},
        {m_hapticAction, path("/user/hand/left/output/haptic")},
        {m_hapticAction, path("/user/hand/right/output/haptic")},
    });
#endif
}

#ifdef MGFX_ENABLE_XR
XRTrackingSampleResult XRSwapchain::syncActionsForCurrentFrame() {
    if (!m_sessionRunning || m_session == XR_NULL_HANDLE ||
        m_actionSet == XR_NULL_HANDLE || !m_frameReceipt.frameBegun) {
        return {XRTrackingSampleStatus::TemporarilyUnavailable,
                XRTrackingSampleStage::None, 0};
    }
    if (m_actionsSyncedForFrame) {
        return {XRTrackingSampleStatus::Sampled,
                XRTrackingSampleStage::None, 0};
    }

    XrActiveActionSet activeActionSet{};
    activeActionSet.actionSet = m_actionSet;
    activeActionSet.subactionPath = XR_NULL_PATH;

    XrActionsSyncInfo syncInfo{XR_TYPE_ACTIONS_SYNC_INFO};
    syncInfo.countActiveActionSets = 1;
    syncInfo.activeActionSets = &activeActionSet;
    const XrResult result = xrSyncActions(m_session, &syncInfo);
    if (XR_FAILED(result)) {
        return trackingFailure(XRTrackingSampleStage::SyncActions, result);
    }
    m_actionsSyncedForFrame = true;
    return {XRTrackingSampleStatus::Sampled,
            XRTrackingSampleStage::None, 0};
}

XRTrackingSampleResult XRSwapchain::readController(
    int handIndex, XRControllerSample& out) const {
    out = {};
    const bool left = handIndex == 0;
    const XrPath handPath = left ? m_leftHandPath : m_rightHandPath;
    const XrSpace handSpace = left ? m_leftHandSpace : m_rightHandSpace;
    const XRTrackingSampleStage locateStage = left
        ? XRTrackingSampleStage::LocateLeftHand
        : XRTrackingSampleStage::LocateRightHand;

    XrActionStateGetInfo getInfo{XR_TYPE_ACTION_STATE_GET_INFO};
    getInfo.subactionPath = handPath;

    XrActionStatePose poseState{XR_TYPE_ACTION_STATE_POSE};
    getInfo.action = m_poseAction;
    XrResult result = xrGetActionStatePose(m_session, &getInfo, &poseState);
    if (XR_FAILED(result)) return trackingFailure(locateStage, result);

    if (poseState.isActive) {
        XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
        result = xrLocateSpace(
            handSpace, m_appSpace, m_frameState.predictedDisplayTime,
            &location);
        if (XR_FAILED(result)) return trackingFailure(locateStage, result);
        out.pose.tracked = isFullyTrackedSpacePose(location.locationFlags);
        if (out.pose.tracked) copyPose(location.pose, out.pose);
    }

    XrActionStateFloat scalar{XR_TYPE_ACTION_STATE_FLOAT};
    getInfo.action = m_triggerAction;
    result = xrGetActionStateFloat(m_session, &getInfo, &scalar);
    if (XR_FAILED(result)) {
        return trackingFailure(XRTrackingSampleStage::ReadTrigger, result);
    }
    if (scalar.isActive) out.trigger = scalar.currentState;

    scalar = {XR_TYPE_ACTION_STATE_FLOAT};
    getInfo.action = m_gripAction;
    result = xrGetActionStateFloat(m_session, &getInfo, &scalar);
    if (XR_FAILED(result)) {
        return trackingFailure(XRTrackingSampleStage::ReadGrip, result);
    }
    if (scalar.isActive) out.grip = scalar.currentState;

    XrActionStateVector2f stick{XR_TYPE_ACTION_STATE_VECTOR2F};
    getInfo.action = m_thumbstickAction;
    result = xrGetActionStateVector2f(m_session, &getInfo, &stick);
    if (XR_FAILED(result)) {
        return trackingFailure(XRTrackingSampleStage::ReadThumbstick, result);
    }
    if (stick.isActive) {
        out.thumbstickX = stick.currentState.x;
        out.thumbstickY = stick.currentState.y;
    }

    XrActionStateBoolean button{XR_TYPE_ACTION_STATE_BOOLEAN};
    getInfo.action = m_primaryAction;
    result = xrGetActionStateBoolean(m_session, &getInfo, &button);
    if (XR_FAILED(result)) {
        return trackingFailure(XRTrackingSampleStage::ReadPrimary, result);
    }
    out.primaryPressed = button.isActive && button.currentState;

    button = {XR_TYPE_ACTION_STATE_BOOLEAN};
    getInfo.action = m_secondaryAction;
    result = xrGetActionStateBoolean(m_session, &getInfo, &button);
    if (XR_FAILED(result)) {
        return trackingFailure(XRTrackingSampleStage::ReadSecondary, result);
    }
    out.secondaryAvailable = button.isActive;
    out.secondaryPressed = button.isActive && button.currentState;

    button = {XR_TYPE_ACTION_STATE_BOOLEAN};
    getInfo.action = m_menuAction;
    result = xrGetActionStateBoolean(m_session, &getInfo, &button);
    if (XR_FAILED(result)) {
        return trackingFailure(XRTrackingSampleStage::ReadMenu, result);
    }
    out.menuPressed = button.isActive && button.currentState;

    return {XRTrackingSampleStatus::Sampled,
            XRTrackingSampleStage::None, 0};
}
#endif

void XRSwapchain::syncInput() {
    XRTrackingSample ignored{};
    (void)sampleTracking(ignored);
}

#ifdef MGFX_ENABLE_XR
static XRSwapchain::HandState getHand(XrSession session, XrSpace space, XrSpace appSpace, XrTime time, XrAction poseAction, XrAction triggerAction, XrPath subPath) {
    XRSwapchain::HandState state{};
    if (session == XR_NULL_HANDLE || space == XR_NULL_HANDLE || appSpace == XR_NULL_HANDLE) {
        return state;
    }
    XrActionStateGetInfo getInfo{XR_TYPE_ACTION_STATE_GET_INFO};
    getInfo.action = poseAction;
    getInfo.subactionPath = subPath;
    XrActionStatePose poseState{XR_TYPE_ACTION_STATE_POSE};
    if (XR_FAILED(xrGetActionStatePose(session, &getInfo, &poseState))) {
        return state;
    }
    state.isActive = poseState.isActive == XR_TRUE;

    if (state.isActive) {
        XrSpaceLocation spaceLocation{XR_TYPE_SPACE_LOCATION};
        if (XR_SUCCEEDED(xrLocateSpace(space, appSpace, time, &spaceLocation)) &&
            (spaceLocation.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) &&
            (spaceLocation.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) {
            state.pose.position[0] = spaceLocation.pose.position.x;
            state.pose.position[1] = spaceLocation.pose.position.y;
            state.pose.position[2] = spaceLocation.pose.position.z;
            state.pose.orientation[0] = spaceLocation.pose.orientation.x;
            state.pose.orientation[1] = spaceLocation.pose.orientation.y;
            state.pose.orientation[2] = spaceLocation.pose.orientation.z;
            state.pose.orientation[3] = spaceLocation.pose.orientation.w;
        } else {
            state.isActive = false;
        }

        XrActionStateFloat triggerState{XR_TYPE_ACTION_STATE_FLOAT};
        getInfo.action = triggerAction;
        if (XR_SUCCEEDED(xrGetActionStateFloat(session, &getInfo, &triggerState))) {
            state.trigger = triggerState.currentState;
        }
    }
    return state;
}
#endif

XRSwapchain::HandState XRSwapchain::getLeftHand() const {
    if (m_cachedTrackingResult.sampled()) {
        HandState result{};
        const auto& source = m_cachedTrackingSample.left;
        result.isActive = source.pose.tracked;
        result.trigger = source.trigger;
        result.pose.position[0] = source.pose.position[0];
        result.pose.position[1] = source.pose.position[1];
        result.pose.position[2] = source.pose.position[2];
        result.pose.orientation[0] = source.pose.orientation[0];
        result.pose.orientation[1] = source.pose.orientation[1];
        result.pose.orientation[2] = source.pose.orientation[2];
        result.pose.orientation[3] = source.pose.orientation[3];
        return result;
    }
#ifdef MGFX_ENABLE_XR
    return mgfx::vk::getHand(m_session, m_leftHandSpace, m_appSpace, m_frameState.predictedDisplayTime, m_poseAction, m_triggerAction, m_leftHandPath);
#else
    return {};
#endif
}

XRSwapchain::HandState XRSwapchain::getRightHand() const {
    if (m_cachedTrackingResult.sampled()) {
        HandState result{};
        const auto& source = m_cachedTrackingSample.right;
        result.isActive = source.pose.tracked;
        result.trigger = source.trigger;
        result.pose.position[0] = source.pose.position[0];
        result.pose.position[1] = source.pose.position[1];
        result.pose.position[2] = source.pose.position[2];
        result.pose.orientation[0] = source.pose.orientation[0];
        result.pose.orientation[1] = source.pose.orientation[1];
        result.pose.orientation[2] = source.pose.orientation[2];
        result.pose.orientation[3] = source.pose.orientation[3];
        return result;
    }
#ifdef MGFX_ENABLE_XR
    return mgfx::vk::getHand(m_session, m_rightHandSpace, m_appSpace, m_frameState.predictedDisplayTime, m_poseAction, m_triggerAction, m_rightHandPath);
#else
    return {};
#endif
}

void XRSwapchain::applyHaptic(bool leftHand, float amplitude,
                              float durationSeconds, float frequency) {
#ifdef MGFX_ENABLE_XR
    if (!m_sessionRunning || m_hapticAction == XR_NULL_HANDLE) return;

    XrHapticActionInfo actionInfo{XR_TYPE_HAPTIC_ACTION_INFO};
    actionInfo.action = m_hapticAction;
    actionInfo.subactionPath = leftHand ? m_leftHandPath : m_rightHandPath;

    XrHapticVibration vibration{XR_TYPE_HAPTIC_VIBRATION};
    vibration.amplitude = std::clamp(amplitude, 0.0f, 1.0f);
    vibration.duration = static_cast<XrDuration>(
        std::max(durationSeconds, 0.0f) * 1'000'000'000.0f);
    vibration.frequency = std::max(frequency, 0.0f);

    const XrResult result = xrApplyHapticFeedback(
        m_session, &actionInfo,
        reinterpret_cast<const XrHapticBaseHeader*>(&vibration));
    if (XR_FAILED(result)) {
        std::fprintf(stderr, "[mgfx::xr] xrApplyHapticFeedback failed (%d)\n",
                     static_cast<int>(result));
    }
#else
    (void)leftHand;
    (void)amplitude;
    (void)durationSeconds;
    (void)frequency;
#endif
}

void XRSwapchain::recordFrameFailure(
    XRFrameStage stage, int32_t nativeResult) noexcept {
    // Preserve the first presentation failure: cleanup failures are useful
    // diagnostics only if no earlier operation already explains the lost frame.
    if (m_frameReceipt.disposition != XRFrameDisposition::Failed) {
        m_frameReceipt.disposition = XRFrameDisposition::Failed;
        m_frameReceipt.failureStage = stage;
        m_frameReceipt.nativeResult = nativeResult;
    }
}

} // namespace mgfx::vk
