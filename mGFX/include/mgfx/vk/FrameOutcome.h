#pragma once

#include <cstdint>

namespace mgfx::vk {

// Facts observable at the presentation boundary. Recoverable native
// lifecycle failures are explicit host outcomes; programming errors and
// unclassified failures retain the exception path. No outcome grants the
// renderer authority over simulation.
enum class FrameOutcome : std::uint8_t {
    // Keep the historical desktop values stable. FrameOutcome is a compact
    // value type used across host/runtime boundaries, so adding a transport
    // must not silently renumber established diagnostics or persisted traces.
    SkippedZeroExtent = 0,
    SkippedSwapchainRecreated = 1,
    // A presentation-sized resource owner failed before FrameLoop began
    // recording. No command buffer or present request exists for this step.
    SkippedRenderTargetRebuildFailed = 2,
    // A finite WSI acquire timed out without acquiring an image or signaling
    // the image-ready semaphore. The host remains responsive and retries.
    SkippedImageUnavailable = 3,
    SubmittedPresented = 4,
    SubmittedSwapchainRecreated = 5,
    // Queue submission occurred, but a required post-present recreation was
    // deferred because the host became non-drawable.
    SubmittedSwapchainRecreationDeferred = 6,
    // The current native surface generation is unusable. The host must retire
    // surface-referencing resources, replace the platform surface, verify that
    // the preserved device/queue family can present to it, then resume.
    SurfaceReplacementRequired = 7,
    // The logical-device ownership domain is unusable. Surface-only recovery
    // is insufficient; the host must rebuild every device-owned resource.
    DeviceReconstructionRequired = 8,

    // Transport-neutral additions start after the historical range.
    // The active compositor deliberately supplied no drawable frame (for
    // example OpenXR shouldRender=false). No Vulkan submission occurred.
    SkippedPresentationUnavailable = 9,
    // Vulkan accepted the command buffer, but the active presentation
    // transport did not confirm a visible/compositor submission.
    SubmittedPresentationSkipped = 10,
    // A renderer-owned target replacement awaits nonblocking proof that the
    // previous generation's accepted graphics submissions have completed.
    SkippedRenderTargetRetirementPending = 11,
};

[[nodiscard]] constexpr bool frameOutcomeSubmitted(FrameOutcome outcome) noexcept {
    return outcome == FrameOutcome::SubmittedPresented ||
           outcome == FrameOutcome::SubmittedPresentationSkipped ||
           outcome == FrameOutcome::SubmittedSwapchainRecreated ||
           outcome == FrameOutcome::SubmittedSwapchainRecreationDeferred;
}

// A recreation after submit is deliberately not presentation confirmation:
// vkQueuePresentKHR accepted a request, but its visible result is no longer a
// stable fact for the host to report as a completed desktop presentation.
[[nodiscard]] constexpr bool frameOutcomePresentationConfirmed(FrameOutcome outcome) noexcept {
    return outcome == FrameOutcome::SubmittedPresented;
}

[[nodiscard]] constexpr bool frameOutcomeRequiresSurfaceReplacement(
    FrameOutcome outcome) noexcept {
    return outcome == FrameOutcome::SurfaceReplacementRequired;
}

[[nodiscard]] constexpr bool frameOutcomeRequiresDeviceReconstruction(
    FrameOutcome outcome) noexcept {
    return outcome == FrameOutcome::DeviceReconstructionRequired;
}

[[nodiscard]] constexpr bool frameOutcomeRequiresHostRecovery(
    FrameOutcome outcome) noexcept {
    return frameOutcomeRequiresSurfaceReplacement(outcome) ||
           frameOutcomeRequiresDeviceReconstruction(outcome);
}

}  // namespace mgfx::vk
