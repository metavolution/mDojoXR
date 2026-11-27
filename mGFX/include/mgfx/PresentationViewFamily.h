#pragma once

// PresentationViewFamily resolves one logical renderer frame into the concrete
// view targets owned by the active presentation transport.
//
// Why this exists:
//   * FrameLoop owns cadence + submit/present/end-frame.
//   * Engine owns renderer sequencing.
//   * PresentationViewFamily owns the short-lived mapping between those two:
//       mono/SBS desktop viewports OR OpenXR runtime eye images.
//
// Keeping image acquisition and its exceptional release path here prevents the
// core Engine frame loop from becoming a transport switch statement. The
// object is deliberately frame-local and move-disabled: successfully waited
// images are borrowed for one recording transaction and are either released
// on exceptional exit or handed to FrameLoop's post-submit ownership commit.
// Acquired images whose wait fails remain XRSwapchain's teardown obligation.

#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>

#include "mgfx/Camera.h"
#include "mgfx/FrameRenderTypes.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/PresentationOutputLayout.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/XRSwapchain.h"

namespace mgfx {

class PresentationViewFamily final {
public:
    struct View {
        std::uint32_t eyeIndex = 0;
        std::uint32_t resourceViewSlot = 0;
        const Camera* camera = nullptr;

        VkImage targetImage = VK_NULL_HANDLE;
        VkImageView targetImageView = VK_NULL_HANDLE;
        VkImageView stereoArrayTargetImageView = VK_NULL_HANDLE;
        FrameImageTarget densityMap{};
        VkExtent2D extent{0, 0};
        VkOffset2D offset{0, 0};

        bool hasXrPose = false;
        vk::XRSwapchain::ViewPose xrPose{};
        bool targetAcquired = false;

        [[nodiscard]] const vk::XRSwapchain::ViewPose* xrPosePtr() const noexcept {
            return hasXrPose ? &xrPose : nullptr;
        }
    };

    PresentationViewFamily(vk::FrameLoop& frameLoop,
                           const vk::FrameContext& frame,
                           const Camera& leftCamera,
                           const Camera& rightCamera,
                           bool stereoRequested);
    ~PresentationViewFamily();

    PresentationViewFamily(const PresentationViewFamily&) = delete;
    PresentationViewFamily& operator=(const PresentationViewFamily&) = delete;
    PresentationViewFamily(PresentationViewFamily&&) = delete;
    PresentationViewFamily& operator=(PresentationViewFamily&&) = delete;

    [[nodiscard]] bool viewsValid() const noexcept { return m_viewsValid; }
    [[nodiscard]] bool usesOpenXr() const noexcept { return m_xrCompositor != nullptr; }
    [[nodiscard]] std::uint32_t viewCount() const noexcept { return m_viewCount; }
    // Resolved logical layout before eye acquisition. Native handle aliasing,
    // offsets and attachment identity still require the recorder's final checks.
    [[nodiscard]] PresentationOutputLayout outputLayout() const noexcept {
        if (!m_viewsValid || m_viewCount == 0) return PresentationOutputLayout::Unknown;
        if (usesOpenXr()) return PresentationOutputLayout::IndependentXrViews;
        return m_viewCount == 1 ? PresentationOutputLayout::SingleView
                                : PresentationOutputLayout::SharedViewports;
    }
    [[nodiscard]] const View& resolvedView(std::uint32_t viewIndex) const {
        if (!m_viewsValid || viewIndex >= m_viewCount) {
            throw std::out_of_range("PresentationViewFamily: invalid resolved-view index");
        }
        return m_views[viewIndex];
    }

    // Acquires/waits the transport-owned target lazily. Desktop views are
    // already resolved from FrameContext, so this is a no-op for WSI. OpenXR
    // stays as close as possible to the historical timing: an eye image is not
    // borrowed until the renderer is ready to prepare that eye.
    View& acquireView(std::uint32_t viewIndex);

    [[nodiscard]] std::span<const View> views() const noexcept {
        return std::span<const View>{m_views.data(), m_viewCount};
    }

    // Transfer release responsibility to FrameLoop after command recording.
    // The callback fires after queue acceptance (or with success=false on a
    // failed submission), which is the earliest correct point to release XR
    // images touched by the submitted command buffer.
    void handOffAfterSubmit();

private:
    static constexpr std::uint64_t packEyes(
        const std::array<std::uint32_t, PresentationResourceKey::kMaxViews>& eyes,
        std::uint32_t eyeCount) noexcept;
    static void releaseImagesAfterSubmit(
        void* context, std::uint64_t payload, bool submitSucceeded) noexcept;

    void releaseBorrowedImages() noexcept;

    vk::FrameLoop* m_frameLoop = nullptr;
    vk::XRSwapchain* m_xrCompositor = nullptr;
    std::array<View, PresentationResourceKey::kMaxViews> m_views{};
    std::uint32_t m_viewCount = 0;
    bool m_viewsValid = true;

    std::array<std::uint32_t, PresentationResourceKey::kMaxViews> m_waitedEyes{};
    std::uint32_t m_waitedEyeCount = 0;
    bool m_handedOff = false;
};

} // namespace mgfx
