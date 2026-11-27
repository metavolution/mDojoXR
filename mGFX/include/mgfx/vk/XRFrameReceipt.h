#pragma once

// XRFrameReceipt — copied presentation evidence for one OpenXR frame attempt.
//
// This intentionally contains no OpenXR or Vulkan handles.  It is a bounded
// value that higher-level hosts can inspect without gaining ownership of the
// XR session, swapchain images, or canonical mDojo session state.

#include <cstdint>

namespace mgfx::vk {

enum class XRFrameDisposition : std::uint8_t {
    Idle,
    Begun,
    Skipped,
    Presented,
    SessionEnded,
    Failed,
};

enum class XRFrameStage : std::uint8_t {
    None,
    PollEvents,
    BeginSession,
    EndSession,
    WaitFrame,
    BeginFrame,
    LocateViews,
    AcquireImage,
    WaitImage,
    ReleaseImage,
    SyncInput,
    EndFrame,
};

// Optional CPU call boundaries, using FrameCpuClock nanoseconds. Zero means
// unobserved; XrTime below remains a distinct, uncalibrated clock domain.
struct XRFrameCallTiming {
    std::int64_t waitBegin = 0, waitEnd = 0;
    std::int64_t beginBegin = 0, beginEnd = 0;
    std::int64_t endBegin = 0, endEnd = 0;
};

struct XRFrameReceipt {
    XRFrameDisposition disposition = XRFrameDisposition::Idle;
    XRFrameStage failureStage = XRFrameStage::None;
    std::int32_t nativeResult = 0;

    // Raw XrTime used for this frame.  It is OpenXR-runtime-local temporal
    // provenance, not wall-clock time.
    std::int64_t predictedDisplayTime = 0;
    std::int64_t predictedDisplayPeriod = 0;
    XRFrameCallTiming callTiming{};
    bool shouldRender = false;
    bool frameBegun = false;
    bool projectionSubmitted = false;

    std::uint32_t locatedViewCount = 0;
    std::uint32_t acquiredImageCount = 0;
    std::uint32_t waitedImageCount = 0;
    std::uint32_t submittedImageCount = 0;
    std::uint32_t releasedImageCount = 0;

    [[nodiscard]] constexpr bool failed() const noexcept {
        return disposition == XRFrameDisposition::Failed;
    }

    [[nodiscard]] constexpr bool sessionEnded() const noexcept {
        return disposition == XRFrameDisposition::SessionEnded;
    }

    // A projection layer is admissible only after views were located and one
    // waited image per located view reached an accepted Vulkan submission and
    // was successfully released back to the OpenXR runtime.
    [[nodiscard]] constexpr bool projectionReady() const noexcept {
        return frameBegun && shouldRender && !failed() && locatedViewCount != 0 &&
               waitedImageCount >= locatedViewCount &&
               submittedImageCount >= locatedViewCount &&
               releasedImageCount >= locatedViewCount;
    }
};

}  // namespace mgfx::vk
