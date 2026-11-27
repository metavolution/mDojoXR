#pragma once

#include <vulkan/vulkan.h>
#include <cstdint>
#include <array>
#include <optional>
#include <span>
#include <vector>

#include "mgfx/vk/XRFrameReceipt.h"
#include "mgfx/vk/XRTrackingSample.h"
#include "mgfx/vk/XRReferenceSpaceContinuity.h"
#include "mgfx/vk/XRDiagnosticViewRecipe.h"
#include "mgfx/vk/XRFixedFoveation.h"
#include "mgfx/vk/XRDisplayRefresh.h"
#include "mgfx/vk/RecordedViewOrigins.h"

#ifdef MGFX_ENABLE_XR
#define XR_USE_GRAPHICS_API_VULKAN
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#endif

namespace mgfx::vk {

class XRContext;
class Device;

class XRSwapchain {
public:
    XRSwapchain(XRContext& xrContext, VkInstance vkInstance, const Device& device);
    ~XRSwapchain();
    XRSwapchain(const XRSwapchain&) = delete;
    XRSwapchain& operator=(const XRSwapchain&) = delete;
    XRSwapchain(XRSwapchain&&) = delete;
    XRSwapchain& operator=(XRSwapchain&&) = delete;

    // Initialize the one graphics-backed XrSession plus its presentation and
    // action resources. The session lifecycle remains owned here.
    void initialize(uint32_t queueFamilyIndex, uint32_t queueIndex,
                    bool diagnosticTest = false, float eyeRenderScale = 1.0f,
                    std::optional<VkExtent2D> fixedEyeExtent = std::nullopt,
                    std::optional<XRFixedFoveationRequest> fixedFoveation = std::nullopt,
                    XRDiagnosticViewRecipe diagnosticRecipe = kXRDiagnosticViewRecipe,
                    float displayRefreshRateHz = 0.0f);
    [[nodiscard]] XRDisplayRefreshFacts displayRefreshFacts() const noexcept { return m_displayRefreshFacts; }
    void setDiagnosticViewTime(double seconds) noexcept { m_diagnosticViewTime = seconds; }
    [[nodiscard]] bool diagnosticTest() const noexcept { return m_diagnosticTest; }
    // A transfer-capable left-eye image is exposed only while this frame owns
    // a successfully waited image. The runtime retains image ownership.
    [[nodiscard]] VkImage readbackImage() const noexcept;
    [[nodiscard]] std::optional<XRFixedFoveationState> fixedFoveationState() const noexcept {
        return m_generation != 0 ? m_fixedFoveationState : std::nullopt;
    }
    // Available only for the current successfully waited image. C04 must still
    // admit all targets, pipelines and layouts before using this association.
    [[nodiscard]] std::optional<XRAcquiredDensityMap> acquiredDensityMap(uint32_t eyeIndex) const noexcept;

    void pollEvents();
    bool shouldRender() const;

    // Begin one OpenXR frame transaction. This method is intentionally
    // idempotent while a frame is already begun: a future application host can
    // prepare XR *before* its durable simulation step, sample poses at the
    // resulting predicted display time, and let FrameLoop consume that same
    // frame without issuing a second xrWaitFrame/xrBeginFrame pair.
    [[nodiscard]] const XRFrameReceipt& prepareFrame();

    // Low-level compatibility operations. New host code should prefer
    // prepareFrame(); FrameLoop also uses that idempotent boundary.
    void waitFrame();
    void beginFrame();
    void endFrame() noexcept;
    // Cold opt-in; observes existing calls without changing frame ownership.
    void setFrameTraceEnabled(bool enabled) noexcept { m_frameTraceEnabled = enabled; }

    [[nodiscard]] const XRFrameReceipt& frameReceipt() const noexcept { return m_frameReceipt; }

    // Copy head/controllers from the *currently prepared frame*. Poses are
    // located at the exact predicted display time recorded in frameReceipt().
    // Input/tracking failure is deliberately separate from presentation
    // failure: a controller/action problem may trigger app fallback while the
    // compositor can still receive a valid stereo frame.
    [[nodiscard]] XRTrackingSampleResult sampleTracking(XRTrackingSample& out);

    // Acquisition identity of the last successfully sampled LOCAL origin.
    // Separate from presentation-resource generation and native lifetimes.
    [[nodiscard]] std::uint64_t trackingContinuityGeneration() const noexcept {
        return m_referenceSpaceContinuity.generation();
    }

    // XR swapchain operations per eye. Acquisition/wait are typed so an API
    // failure or timeout can never masquerade as image index 0. Each eye owns
    // one acquire/wait/release obligation per frame; only a successful wait
    // grants release eligibility. Unsettled obligations prevent frame reuse.
    [[nodiscard]] std::optional<uint32_t> acquireImage(uint32_t eyeIndex);
    [[nodiscard]] bool waitImage(uint32_t eyeIndex);
    void releaseImage(uint32_t eyeIndex) noexcept;

    // Called only after Vulkan queue submission accepts all eye-image work.
    // This is presentation evidence, not canonical session authority.
    void markProjectionSubmissionAccepted(uint32_t imageCount) noexcept;

    uint32_t viewCount() const;
    VkImage image(uint32_t eyeIndex, uint32_t imageIndex) const;
    VkImageView imageView(uint32_t eyeIndex, uint32_t imageIndex) const;
    [[nodiscard]] bool stereoArraySwapchain() const noexcept { return m_stereoArraySwapchain; }
    [[nodiscard]] VkImageView stereoArrayImageView(uint32_t imageIndex) const noexcept;
    VkExtent2D extent(uint32_t eyeIndex) const;
    [[nodiscard]] VkExtent2D recommendedExtent(uint32_t eyeIndex) const noexcept {
        return eyeIndex < m_recommendedExtents.size()
            ? m_recommendedExtents[eyeIndex] : VkExtent2D{0, 0};
    }

    // Immutable compositor presentation metadata. The renderer uses this same
    // value contract as desktop WSI, so presentation-sized resources do not
    // need to know which transport owns the final image. `extent()` is the
    // maximum configured eye extent; per-eye rendering still uses extent(eye).
    [[nodiscard]] VkExtent2D extent() const noexcept { return m_presentationExtent; }
    [[nodiscard]] VkFormat colorFormat() const noexcept { return m_colorFormat; }
    [[nodiscard]] std::uint64_t generation() const noexcept { return m_generation; }

    // Off-center projection and pose.
    struct ViewPose {
        float orientation[4]; // x, y, z, w
        float position[3];    // x, y, z
        float fov[4];         // angleLeft, angleRight, angleUp, angleDown
        XRDiagnosticViewRecipe diagnosticRecipe{}; // Unknown for live runtime views.
        RecordedViewOrigin origin = RecordedViewOrigin::Unknown;
    };
    // Allocation-free render-path overload. The caller supplies bounded
    // storage and receives the active count; a runtime view family larger
    // than that storage fails closed before presentation resources are used.
    bool locateViews(std::span<ViewPose> outViews, uint32_t& outCount);

    // Compatibility adapter for non-hot callers. Render code should prefer
    // the span overload above to preserve frame-time allocation guarantees.
    bool locateViews(std::vector<ViewPose>& outViews);

    struct HandState {
        bool isActive = false;
        ViewPose pose{};
        float trigger = 0.0f;
    };

    // Compatibility helpers for the renderer prototype. Application-level XR
    // input should use sampleTracking() through an adapter so all channels and
    // failure semantics stay coherent.
    void syncInput();
    HandState getLeftHand() const;
    HandState getRightHand() const;
    HandState getHand(bool leftHand) const {
        return leftHand ? getLeftHand() : getRightHand();
    }
    void applyHaptic(bool leftHand, float amplitude = 0.5f, float durationSeconds = 0.1f,
                     float frequency = 0.0f);

private:
    XRDisplayRefreshFacts m_displayRefreshFacts{};
    bool m_diagnosticTest = false;
    bool m_frameTraceEnabled = false;
    XRDiagnosticViewRecipe m_diagnosticRecipe = kXRDiagnosticViewRecipe;
    bool m_initializationAttempted = false;
    double m_diagnosticViewTime = 0.0;
    void destroyResources() noexcept;
    void initializeActions();
    void recordFrameFailure(XRFrameStage stage, int32_t nativeResult) noexcept;

#ifdef MGFX_ENABLE_XR
    void requestDisplayRefreshAfterBegin();
    PFN_xrEnumerateDisplayRefreshRatesFB m_enumerateDisplayRefreshRates = nullptr;
    PFN_xrRequestDisplayRefreshRateFB m_requestDisplayRefreshRate = nullptr;
    PFN_xrGetDisplayRefreshRateFB m_getDisplayRefreshRate = nullptr;
    [[nodiscard]] bool ensureImagesSettled() noexcept;
    [[nodiscard]] XRTrackingSampleResult syncActionsForCurrentFrame();
    [[nodiscard]] XRTrackingSampleResult readController(
        int handIndex, XRControllerSample& out) const;
#endif

    XRContext& m_xrContext;
    const Device& m_device; // Borrowed; Context destroys XR resources first.
    VkInstance m_vkInstance;
    VkPhysicalDevice m_vkPhysicalDevice;
    VkDevice m_vkDevice;
    XRFrameReceipt m_frameReceipt{};
    XRTrackingSample m_cachedTrackingSample{};
    XRReferenceSpaceContinuity m_referenceSpaceContinuity{};
    VkExtent2D m_presentationExtent{0, 0};
    std::array<VkExtent2D, 2> m_recommendedExtents{};
    VkFormat m_colorFormat = VK_FORMAT_UNDEFINED;
    std::uint64_t m_generation = 0;
    std::optional<XRFixedFoveationState> m_fixedFoveationState;
    XRTrackingSampleResult m_cachedTrackingResult{};
    bool m_stereoArraySwapchain = false;
    uint32_t m_logicalViewCount = 0;

#ifdef MGFX_ENABLE_XR
    XrSession m_session = XR_NULL_HANDLE;
    XrSpace m_appSpace = XR_NULL_HANDLE;
    XrSpace m_viewSpace = XR_NULL_HANDLE;
    XrFrameState m_frameState{};
    bool m_sessionRunning = false;
    bool m_actionsSyncedForFrame = false;

    struct EyeSwapchain {
        // Native image ownership outlives the copied frame receipt. In
        // particular, a timeout must not become Available on receipt reset.
        enum class ImageState : std::uint8_t {
            Available,
            Acquired,
            Waited,
            Released,
            ReleaseFailed,
        };
        XrSwapchain handle = XR_NULL_HANDLE;
        uint32_t width = 0;
        uint32_t height = 0;
        bool transferSource = false;
        std::vector<XrSwapchainImageVulkanKHR> images;
        std::vector<VkImageView> imageViews;
        std::vector<VkImageView> rightLayerImageViews;
        std::vector<VkImageView> arrayImageViews;
        struct DensityImage {
            VkImage image = VK_NULL_HANDLE; // Runtime-owned.
            VkExtent2D extent{0, 0};
            VkImageView view = VK_NULL_HANDLE; // Application-owned.
        };
        std::vector<DensityImage> densityImages;
        ImageState imageState = ImageState::Available;
        uint32_t acquiredIndex = 0;
        std::uint8_t stereoAcquiredMask = 0;
        std::uint8_t stereoWaitedMask = 0;
        std::uint8_t stereoReleasedMask = 0;
    };
    std::vector<EyeSwapchain> m_swapchains;
    void initializeEyeImages(EyeSwapchain& eye, bool density, bool stereoArray = false);

    std::vector<XrView> m_views;

    XrActionSet m_actionSet = XR_NULL_HANDLE;
    XrPath m_leftHandPath = XR_NULL_PATH;
    XrPath m_rightHandPath = XR_NULL_PATH;
    XrAction m_poseAction = XR_NULL_HANDLE;
    XrAction m_triggerAction = XR_NULL_HANDLE;
    XrAction m_gripAction = XR_NULL_HANDLE;
    XrAction m_thumbstickAction = XR_NULL_HANDLE;
    XrAction m_primaryAction = XR_NULL_HANDLE;
    XrAction m_secondaryAction = XR_NULL_HANDLE;
    XrAction m_menuAction = XR_NULL_HANDLE;
    XrAction m_hapticAction = XR_NULL_HANDLE;
    XrSpace m_leftHandSpace = XR_NULL_HANDLE;
    XrSpace m_rightHandSpace = XR_NULL_HANDLE;
#endif
};

// RAII pairing for host-prepared OpenXR frames. Multiple nested scopes are
// safe: prepareFrame() is idempotent, and finish() checks the live receipt, so
// whichever scope reaches the boundary first performs the single xrEndFrame.
//
// A Quest host can therefore create this scope *before* SessionExecution, use
// MgfxXRTrackingSource to admit tracking at the predicted display time, and
// still satisfy OpenXR's begin/end pairing if gameplay terminates before the
// renderer runs. FrameLoop uses the same scope rather than a private policy.
class XRFrameTransaction {
public:
    explicit XRFrameTransaction(XRSwapchain* swapchain) noexcept
        : m_swapchain(swapchain) {}

    ~XRFrameTransaction() noexcept { finish(); }

    XRFrameTransaction(const XRFrameTransaction&) = delete;
    XRFrameTransaction& operator=(const XRFrameTransaction&) = delete;

    [[nodiscard]] bool prepare() {
        if (!m_swapchain) return false;
        (void)m_swapchain->prepareFrame();
        return m_swapchain->frameReceipt().frameBegun;
    }

    void finish() noexcept {
        if (!m_swapchain || !m_swapchain->frameReceipt().frameBegun) return;
        m_swapchain->endFrame();
    }

    [[nodiscard]] bool active() const noexcept {
        return m_swapchain && m_swapchain->frameReceipt().frameBegun;
    }

private:
    XRSwapchain* m_swapchain = nullptr;
};

} // namespace mgfx::vk
