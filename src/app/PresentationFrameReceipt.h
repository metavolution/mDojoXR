#pragma once

// Copied presentation facts for one completed frame attempt.
//
// This value object deliberately describes ownership generations without
// naming a transport. Desktop WSI uses both `nativeSurface` and `presentation`;
// OpenXR compositor presentation has no native VkSurfaceKHR, so
// `nativeSurface == 0` and `presentation` identifies the XR image family.
// Neither value is simulation truth and neither borrows a renderer object.

#include <cstdint>
#include <type_traits>

#include "mgfx/vk/FrameLoop.h"

namespace mdojo {

struct PresentationGeneration {
    // Device is app-owned lifetime identity. Native-surface and presentation
    // generations are transport facts beneath that device. Keeping all three
    // explicit makes reconstruction diagnostics comparable without requiring
    // desktop WSI terminology in compositor-only hosts.
    std::uint64_t device = 1;
    std::uint64_t nativeSurface = 0;
    std::uint64_t presentation = 0;
};

struct FrameReceipt {
    mgfx::vk::FrameOutcome outcome = mgfx::vk::FrameOutcome::SkippedZeroExtent;
    bool queueSubmissionAccepted = false;
    bool presentationConfirmed = false;
    PresentationGeneration beginGeneration{};
    PresentationGeneration endGeneration{};
    mgfx::vk::FrameLoop::PresentationFault fault{};
    mgfx::vk::FrameTimingSample timing{};
};

[[nodiscard]] inline FrameReceipt makeFrameReceipt(
    const mgfx::vk::FrameLoop& frameLoop,
    mgfx::vk::FrameOutcome outcome,
    PresentationGeneration beginGeneration,
    PresentationGeneration endGeneration) noexcept {
    return {
        .outcome = outcome,
        .queueSubmissionAccepted = frameLoop.queueSubmissionAccepted(),
        .presentationConfirmed = mgfx::vk::frameOutcomePresentationConfirmed(outcome),
        .beginGeneration = beginGeneration,
        .endGeneration = endGeneration,
        .fault = frameLoop.presentationFault(),
        .timing = frameLoop.lastTimingSample(),
    };
}

static_assert(std::is_trivially_copyable_v<FrameReceipt>);

}  // namespace mdojo
