#pragma once

// App-owned bridge from mGFX presentation facts into durable run provenance.
// It is deliberately outside tracking, gameplay, and persistence: a skipped
// or recreated desktop frame must never rewrite what those systems observed.

#include <cstdint>
#include <limits>

#include "mgfx/vk/FrameOutcome.h"
#include "session/SessionRunContext.h"

namespace mdojo {

struct PresentationOutcomeSummary {
    uint32_t submittedFrames = 0;
    uint32_t confirmedFrames = 0;
    uint32_t submittedRecreatedFrames = 0;
    uint32_t skippedZeroExtentFrames = 0;
    uint32_t skippedSwapchainRecreatedFrames = 0;
    uint32_t skippedRenderTargetRebuildFrames = 0;
    // Typed recovery facts are accumulated here and projected as review-only
    // provenance. They never alter tracking, gameplay, or recorder truth.
    uint32_t skippedImageUnavailableFrames = 0;
    uint32_t submittedRecreationDeferredFrames = 0;
    uint32_t surfaceReplacementRequiredFrames = 0;
    uint32_t deviceReconstructionRequiredFrames = 0;
    // A durable session step can continue while the presentation island is
    // retired or a candidate is pending. This is review-only evidence, not a
    // synthetic renderer outcome and never gameplay authority.
    uint32_t suspendedPresentationHostSteps = 0;

    void observePresentationSuspension() noexcept {
        increment(suspendedPresentationHostSteps);
    }

    void observe(mgfx::vk::FrameOutcome outcome,
                 bool recoverySubmissionAccepted = false) noexcept {
        switch (outcome) {
            case mgfx::vk::FrameOutcome::SkippedZeroExtent:
                increment(skippedZeroExtentFrames);
                break;
            case mgfx::vk::FrameOutcome::SkippedSwapchainRecreated:
                increment(skippedSwapchainRecreatedFrames);
                break;
            case mgfx::vk::FrameOutcome::SkippedRenderTargetRebuildFailed:
                increment(skippedRenderTargetRebuildFrames);
                break;
            case mgfx::vk::FrameOutcome::SkippedImageUnavailable:
            case mgfx::vk::FrameOutcome::SkippedPresentationUnavailable:
            case mgfx::vk::FrameOutcome::SkippedRenderTargetRetirementPending:
                // The legacy bucket covers temporary presentation unavailability,
                // including compositor skips and nonblocking target retirement.
                // Waiting is neither a rebuild failure nor accepted submission.
                increment(skippedImageUnavailableFrames);
                break;
            case mgfx::vk::FrameOutcome::SubmittedPresented:
                increment(submittedFrames);
                increment(confirmedFrames);
                break;
            case mgfx::vk::FrameOutcome::SubmittedPresentationSkipped:
                // Queue acceptance is durable evidence even when the compositor
                // did not accept a visible projection for this frame.
                increment(submittedFrames);
                break;
            case mgfx::vk::FrameOutcome::SubmittedSwapchainRecreated:
                increment(submittedFrames);
                increment(submittedRecreatedFrames);
                break;
            case mgfx::vk::FrameOutcome::SubmittedSwapchainRecreationDeferred:
                increment(submittedFrames);
                increment(submittedRecreationDeferredFrames);
                break;
            case mgfx::vk::FrameOutcome::SurfaceReplacementRequired:
                if (recoverySubmissionAccepted) increment(submittedFrames);
                increment(surfaceReplacementRequiredFrames);
                break;
            case mgfx::vk::FrameOutcome::DeviceReconstructionRequired:
                if (recoverySubmissionAccepted) increment(submittedFrames);
                increment(deviceReconstructionRequiredFrames);
                break;
        }
    }

    // Keep the field mapping beside the mGFX outcome mapping. The context
    // remains plain persistence vocabulary and therefore never imports mGFX.
    void applyTo(SessionRunContext& context) const noexcept {
        context.presentationSubmittedFrames = submittedFrames;
        context.presentationConfirmedFrames = confirmedFrames;
        context.presentationSubmittedRecreatedFrames = submittedRecreatedFrames;
        context.presentationSkippedZeroExtentFrames = skippedZeroExtentFrames;
        context.presentationSkippedSwapchainRecreatedFrames =
            skippedSwapchainRecreatedFrames;
        context.presentationSkippedRenderTargetRebuildFrames =
            skippedRenderTargetRebuildFrames;
        context.presentationSkippedImageUnavailableFrames = skippedImageUnavailableFrames;
        context.presentationSubmittedRecreationDeferredFrames =
            submittedRecreationDeferredFrames;
        context.presentationSurfaceReplacementRequiredFrames =
            surfaceReplacementRequiredFrames;
        context.presentationDeviceReconstructionRequiredFrames =
            deviceReconstructionRequiredFrames;
        context.presentationSuspendedHostSteps = suspendedPresentationHostSteps;
    }

private:
    // Durable context fields are uint32_t. Saturation preserves the truthful
    // lower bound for an unusually long process instead of wrapping to a
    // misleading small count.
    static void increment(uint32_t& value) noexcept {
        if (value != std::numeric_limits<uint32_t>::max()) ++value;
    }
};

}  // namespace mdojo
