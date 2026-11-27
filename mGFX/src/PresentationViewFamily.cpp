#include "mgfx/PresentationViewFamily.h"
#include "mgfx/vk/XRError.h"
#include <glm/gtx/quaternion.hpp>

#include <stdexcept>

namespace mgfx {

PresentationViewFamily::PresentationViewFamily(
    vk::FrameLoop& frameLoop,
    const vk::FrameContext& frame,
    const Camera& leftCamera,
    const Camera& rightCamera,
    bool stereoRequested)
    : m_frameLoop(&frameLoop),
      m_xrCompositor(frameLoop.usesOpenXrCompositor() ? frameLoop.xrCompositor() : nullptr) {
    if (m_xrCompositor) {
        std::array<vk::XRSwapchain::ViewPose, PresentationResourceKey::kMaxViews> poses{};
        std::uint32_t locatedCount = 0;
        m_viewsValid = m_xrCompositor->locateViews(poses, locatedCount);
        if (!m_viewsValid) {
            m_viewCount = 0;
            return;
        }
        if (locatedCount == 0 || locatedCount > m_views.size()) {
            throw std::runtime_error(
                "PresentationViewFamily: OpenXR view family exceeds renderer capacity");
        }
        m_viewCount = locatedCount;
        for (std::uint32_t eye = 0; eye < m_viewCount; ++eye) {
            View& view = m_views[eye];
            view.eyeIndex = eye;
            view.resourceViewSlot = eye;
            view.camera = eye == 0 ? &leftCamera : &rightCamera;
            view.extent = m_xrCompositor->extent(eye);
            view.hasXrPose = true;
            view.xrPose = poses[eye];
            const auto& nav = view.camera->xrWorldFromTracking;
            const auto p = nav * glm::vec4(view.xrPose.position[0], view.xrPose.position[1], view.xrPose.position[2], 1.0f);
            const auto q = glm::quat_cast(glm::mat3(nav)) * glm::quat(
                view.xrPose.orientation[3], view.xrPose.orientation[0],
                view.xrPose.orientation[1], view.xrPose.orientation[2]);
            for (int i = 0; i < 3; ++i) view.xrPose.position[i] = p[i];
            view.xrPose.orientation[0] = q.x; view.xrPose.orientation[1] = q.y;
            view.xrPose.orientation[2] = q.z; view.xrPose.orientation[3] = q.w;
            if (view.extent.width == 0 || view.extent.height == 0) {
                throw std::runtime_error(
                    "PresentationViewFamily: OpenXR returned a zero-sized eye extent");
            }
        }
        return;
    }

    if (frame.swapchainImage == VK_NULL_HANDLE ||
        frame.swapchainImageView == VK_NULL_HANDLE ||
        frame.extent.width == 0 || frame.extent.height == 0) {
        throw std::runtime_error(
            "PresentationViewFamily: desktop frame is missing its presentation target");
    }

    m_viewCount = stereoRequested ? 2U : 1U;
    for (std::uint32_t eye = 0; eye < m_viewCount; ++eye) {
        View& view = m_views[eye];
        view.eyeIndex = eye;
        view.resourceViewSlot = eye;
        view.camera = eye == 0 ? &leftCamera : &rightCamera;
        view.targetImage = frame.swapchainImage;
        view.targetImageView = frame.swapchainImageView;
        view.extent = frame.extent;
        view.targetAcquired = true;
    }

    if (m_viewCount == 2) {
        // Side-by-side is a presentation layout, not a different renderer
        // resource family. Both views share the WSI image but own disjoint
        // rectangles, including the odd final column when width is not even.
        const std::uint32_t leftWidth = frame.extent.width / 2U;
        m_views[0].extent.width = leftWidth;
        m_views[1].extent.width = frame.extent.width - leftWidth;
        m_views[1].offset.x = static_cast<std::int32_t>(leftWidth);
        if (m_views[0].extent.width == 0 || m_views[1].extent.width == 0) {
            throw std::runtime_error(
                "PresentationViewFamily: desktop SBS target is too narrow for two views");
        }
    }
}

PresentationViewFamily::~PresentationViewFamily() {
    releaseBorrowedImages();
}

PresentationViewFamily::View& PresentationViewFamily::acquireView(std::uint32_t viewIndex) {
    if (!m_viewsValid || viewIndex >= m_viewCount) {
        throw std::out_of_range("PresentationViewFamily: invalid view index");
    }

    View& view = m_views[viewIndex];
    if (!m_xrCompositor || view.targetAcquired) {
        return view;
    }
    if (m_waitedEyeCount >= m_waitedEyes.size()) {
        throw std::runtime_error(
            "PresentationViewFamily: waited-eye family exceeds renderer capacity");
    }

    const auto imageIndex = m_xrCompositor->acquireImage(view.eyeIndex);
    if (!imageIndex) {
        const auto& receipt = m_xrCompositor->frameReceipt();
        if (receipt.failed())
            throw vk::XRError("PresentationViewFamily: OpenXR eye-image acquisition failed", receipt.nativeResult);
        throw std::runtime_error("PresentationViewFamily: OpenXR eye-image acquisition failed");
    }
    if (!m_xrCompositor->waitImage(view.eyeIndex)) {
        // No successful wait means no release eligibility. XRSwapchain retains
        // this native obligation; our destructor settles only earlier ready eyes.
        const auto& receipt = m_xrCompositor->frameReceipt();
        if (receipt.failed())
            throw vk::XRError("PresentationViewFamily: OpenXR eye-image wait failed", receipt.nativeResult);
        throw std::runtime_error("PresentationViewFamily: OpenXR eye-image wait failed");
    }

    m_waitedEyes[m_waitedEyeCount++] = view.eyeIndex;
    view.targetImage = m_xrCompositor->image(view.eyeIndex, *imageIndex);
    view.targetImageView = m_xrCompositor->imageView(view.eyeIndex, *imageIndex);
    view.stereoArrayTargetImageView = m_xrCompositor->stereoArraySwapchain()
        ? m_xrCompositor->stereoArrayImageView(*imageIndex)
        : VK_NULL_HANDLE;
    if (const auto density = m_xrCompositor->acquiredDensityMap(view.eyeIndex)) {
        if (density->colorImage != view.targetImage || density->eyeIndex != view.eyeIndex ||
            density->imageIndex != *imageIndex || density->generation != m_xrCompositor->generation())
            throw std::runtime_error("PresentationViewFamily: density map does not belong to acquired image");
        view.densityMap = {density->densityImage, density->densityView};
    }
    view.targetAcquired = true;

    if (view.targetImage == VK_NULL_HANDLE || view.targetImageView == VK_NULL_HANDLE) {
        throw std::runtime_error(
            "PresentationViewFamily: OpenXR acquired an incomplete Vulkan target");
    }
    return view;
}

void PresentationViewFamily::handOffAfterSubmit() {
    if (!m_xrCompositor || m_waitedEyeCount == 0 || m_handedOff) return;
    if (!m_frameLoop->enqueueSubmitCommit({
            .handler = &releaseImagesAfterSubmit,
            .context = m_xrCompositor,
            .payload = packEyes(m_waitedEyes, m_waitedEyeCount),
        })) {
        throw std::runtime_error(
            "PresentationViewFamily: XR image release exceeded FrameLoop submission budget");
    }
    m_handedOff = true;
}

constexpr std::uint64_t PresentationViewFamily::packEyes(
    const std::array<std::uint32_t, PresentationResourceKey::kMaxViews>& eyes,
    std::uint32_t eyeCount) noexcept {
    return (static_cast<std::uint64_t>(eyeCount) << 32U) |
           (static_cast<std::uint64_t>(eyes[0]) << 16U) |
           static_cast<std::uint64_t>(eyes[1]);
}

void PresentationViewFamily::releaseImagesAfterSubmit(
    void* context, std::uint64_t payload, bool submitSucceeded) noexcept {
    auto* const swapchain = static_cast<vk::XRSwapchain*>(context);
    if (!swapchain) return;

    const auto eyeCount = static_cast<std::uint32_t>(payload >> 32U);
    const std::array<std::uint32_t, PresentationResourceKey::kMaxViews> eyes{
        static_cast<std::uint32_t>((payload >> 16U) & 0xFFFFU),
        static_cast<std::uint32_t>(payload & 0xFFFFU),
    };

    if (submitSucceeded) {
        swapchain->markProjectionSubmissionAccepted(eyeCount);
    }
    for (std::uint32_t index = 0; index < eyeCount && index < eyes.size(); ++index) {
        swapchain->releaseImage(eyes[index]);
    }
}

void PresentationViewFamily::releaseBorrowedImages() noexcept {
    if (m_handedOff || !m_xrCompositor) return;
    for (std::uint32_t index = 0; index < m_waitedEyeCount; ++index) {
        m_xrCompositor->releaseImage(m_waitedEyes[index]);
    }
    m_waitedEyeCount = 0;
}

} // namespace mgfx
