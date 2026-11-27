#include <cstdint>
#include <cstdio>
#include <limits>

#include "app/PresentationOutcomeSummary.h"
#include "app/PresentationRecoveryNotice.h"
#include "app/TrackingRecoveryNotice.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

bool checkOutcomeProjection() {
    mdojo::PresentationOutcomeSummary summary;
    summary.observe(mgfx::vk::FrameOutcome::SubmittedPresented);
    summary.observe(mgfx::vk::FrameOutcome::SubmittedSwapchainRecreated);
    summary.observe(mgfx::vk::FrameOutcome::SkippedZeroExtent);
    summary.observe(mgfx::vk::FrameOutcome::SkippedSwapchainRecreated);
    summary.observe(mgfx::vk::FrameOutcome::SkippedRenderTargetRebuildFailed);
    summary.observe(mgfx::vk::FrameOutcome::SkippedImageUnavailable);
    summary.observe(mgfx::vk::FrameOutcome::SubmittedSwapchainRecreationDeferred);

    mdojo::SessionRunContext context;
    summary.applyTo(context);
    if (context.presentationSubmittedFrames != 3 ||
        context.presentationConfirmedFrames != 1 ||
        context.presentationSubmittedRecreatedFrames != 1 ||
        context.presentationSkippedZeroExtentFrames != 1 ||
        context.presentationSkippedSwapchainRecreatedFrames != 1 ||
        context.presentationSkippedRenderTargetRebuildFrames != 1) {
        return fail("mGFX outcomes did not project to their distinct context fields");
    }
    if (summary.skippedImageUnavailableFrames != 1 ||
        summary.submittedRecreationDeferredFrames != 1) {
        return fail("runtime lifecycle outcomes were not retained distinctly");
    }
    return true;
}

bool checkRetirementPendingIsAnUnsubmittedWait() {
    mdojo::PresentationOutcomeSummary summary;
    summary.observe(mgfx::vk::FrameOutcome::SkippedRenderTargetRetirementPending);
    mdojo::SessionRunContext context;
    summary.applyTo(context);
    if (context.presentationSkippedImageUnavailableFrames != 1 ||
        context.presentationSubmittedFrames != 0 || context.presentationConfirmedFrames != 0 ||
        context.presentationSkippedRenderTargetRebuildFrames != 0 ||
        context.presentationDeviceReconstructionRequiredFrames != 0 ||
        context.presentationSurfaceReplacementRequiredFrames != 0)
        return fail("retirement wait must be retained without inventing submission or failure");
    summary.skippedImageUnavailableFrames = std::numeric_limits<uint32_t>::max();
    summary.observe(mgfx::vk::FrameOutcome::SkippedRenderTargetRetirementPending);
    return summary.skippedImageUnavailableFrames == std::numeric_limits<uint32_t>::max()
        ? true : fail("retirement wait counter wrapped");
}

bool checkCountersSaturate() {
    mdojo::PresentationOutcomeSummary summary;
    summary.submittedFrames = std::numeric_limits<uint32_t>::max();
    summary.confirmedFrames = std::numeric_limits<uint32_t>::max();
    summary.skippedRenderTargetRebuildFrames = std::numeric_limits<uint32_t>::max();

    summary.observe(mgfx::vk::FrameOutcome::SubmittedPresented);
    summary.observe(mgfx::vk::FrameOutcome::SkippedRenderTargetRebuildFailed);
    return summary.submittedFrames == std::numeric_limits<uint32_t>::max() &&
           summary.confirmedFrames == std::numeric_limits<uint32_t>::max() &&
           summary.skippedRenderTargetRebuildFrames == std::numeric_limits<uint32_t>::max()
        ? true
        : fail("presentation provenance counters wrapped instead of saturating");
}

bool checkRecoveryNoticeConsumesOnlyRenderedRecovery() {
    mdojo::PresentationRecoveryNotice notice;
    if (notice.pending()) return fail("new recovery notice unexpectedly pending");

    notice.observe(mgfx::vk::FrameOutcome::SkippedRenderTargetRebuildFailed, false);
    if (!notice.pending()) return fail("failed target rebuild did not queue recovery notice");

    notice.observe(mgfx::vk::FrameOutcome::SkippedSwapchainRecreated, false);
    if (!notice.pending()) return fail("unrelated presentation skip consumed recovery notice");

    notice.observe(mgfx::vk::FrameOutcome::SubmittedPresented, false);
    if (!notice.pending()) return fail("unrendered recovery notice was consumed");

    notice.observe(mgfx::vk::FrameOutcome::SubmittedSwapchainRecreated, true);
    return !notice.pending()
        ? true
        : fail("rendered submitted recovery did not consume notice");
}

bool checkTrackingRecoveryNoticeIsCriticalPairOnlyAndSubmissionBound() {
    mdojo::TrackingRecoveryNotice notice;
    mdojo::TrackingFrame healthy;
    healthy.headsetTracked = 1;
    healthy.rightControllerTracked = 1;
    healthy.leftControllerTracked = 1;
    notice.observeTracking(healthy);
    if (notice.pending()) return fail("initial healthy tracking queued a recovery notice");

    mdojo::TrackingFrame offHandLoss = healthy;
    offHandLoss.leftControllerTracked = 0;
    notice.observeTracking(offHandLoss);
    notice.observeTracking(healthy);
    if (notice.pending()) return fail("off-hand-only loss queued a critical recovery notice");

    mdojo::TrackingFrame saberLoss = healthy;
    saberLoss.rightControllerTracked = 0;
    notice.observeTracking(saberLoss);
    if (notice.pending()) return fail("tracking loss itself was reported as recovery");

    notice.observeTracking(healthy);
    if (!notice.pending()) return fail("head/saber recovery did not queue a notice");
    notice.observePresentation(mgfx::vk::FrameOutcome::SkippedSwapchainRecreated, true);
    if (!notice.pending()) return fail("skipped frame consumed tracking recovery notice");
    notice.observePresentation(mgfx::vk::FrameOutcome::SubmittedPresented, false);
    if (!notice.pending()) return fail("unrendered tracking recovery notice was consumed");
    notice.observePresentation(mgfx::vk::FrameOutcome::SubmittedSwapchainRecreated, true);
    if (notice.pending()) return fail("submitted tracking recovery banner was not consumed");

    mdojo::TrackingFrame headLoss = healthy;
    headLoss.headsetTracked = 0;
    notice.observeTracking(headLoss);
    notice.observeTracking(healthy);
    if (!notice.pending()) return fail("head recovery did not rearm notice");
    notice.observeTracking(saberLoss);
    if (notice.pending()) return fail("new loss did not suppress stale recovery notice");
    return true;
}

}  // namespace

int main() {
    if (!checkOutcomeProjection() || !checkCountersSaturate() ||
        !checkRetirementPendingIsAnUnsubmittedWait() ||
        !checkRecoveryNoticeConsumesOnlyRenderedRecovery() ||
        !checkTrackingRecoveryNoticeIsCriticalPairOnlyAndSubmissionBound()) return 1;
    std::puts("presentation outcome summary contract ok");
    return 0;
}
