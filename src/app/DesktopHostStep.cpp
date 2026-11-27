#include "app/DesktopHostStep.h"

#include <cstdio>
#include <thread>

#include "app/DesktopPresentationRuntime.h"
#include "app/ScreenshotCapture.h"
#include "app/SessionHostPresentation.h"
#include "mgfx/vk/FrameOutcome.h"
#include "mgfx/vk/Window.h"

namespace mdojo {
namespace {

void reportDesktopRecovery(const DesktopRecoveryResult& result,
                           const DesktopPresentationRecovery& recovery) {
    if (result.progress == DesktopRecoveryProgress::None) return;

    const char* progress = "failed";
    switch (result.progress) {
        case DesktopRecoveryProgress::None: return;
        case DesktopRecoveryProgress::SurfaceReplaced: progress = "surface-replaced"; break;
        case DesktopRecoveryProgress::ReconstructionPending: progress = "device-pending"; break;
        case DesktopRecoveryProgress::DeviceReconstructed: progress = "device-reconstructed"; break;
        case DesktopRecoveryProgress::RetryDeferred: progress = "retry-deferred"; break;
        case DesktopRecoveryProgress::Failed: break;
    }

    const FrameReceipt& trigger = recovery.trigger();
    std::fprintf(stderr,
                 "[mdojoxr] desktop recovery: %s attempt=%u/%u device=%llu "
                 "nativeSurface=%llu presentation=%llu stage=%u result=%d submitted=%s%s%s%s\n",
                 progress, recovery.attempts(),
                 DesktopPresentationRecovery::kMaxReconstructionAttempts,
                 static_cast<unsigned long long>(result.generation.device),
                 static_cast<unsigned long long>(result.generation.nativeSurface),
                 static_cast<unsigned long long>(result.generation.presentation),
                 static_cast<unsigned>(trigger.fault.stage),
                 static_cast<int>(result.result),
                 trigger.queueSubmissionAccepted ? "yes" : "no",
                 result.detail.empty() ? "" : "; ", result.detail.c_str(),
                 result.detail.truncated() ? " [diagnostic truncated]" : "");
}

}  // namespace

DesktopPresentationStepDisposition observeDesktopPresentationStep(
    const std::optional<FrameReceipt>& receipt,
    DesktopPresentationRuntime* desktop,
    DesktopPresentationStepObservers observers,
    bool screenshotTargetStep,
    const DojoHudNoticeAdmission& hudNoticeAdmission,
    bool hasAcceptedCadenceSample,
    double acceptedStepSeconds) {
    // Shared host telemetry observation: records either suspension (when no
    // receipt was produced) or outcome + submitted cadence + phase/attempt timings.
    noteAcceptedStep(receipt, hasAcceptedCadenceSample, acceptedStepSeconds,
                     observers.presentation, observers.submittedFrameStats,
                     observers.submittedFramePhaseStats,
                     observers.frameAttemptTimingStats);
    if (!receipt) {
        return DesktopPresentationStepDisposition::Stable;
    }

    const mgfx::vk::FrameOutcome outcome = receipt->outcome;
    const bool hostRecoveryRequired = mgfx::vk::frameOutcomeRequiresHostRecovery(outcome);

    // Presentation notices describe the attempt that has already happened.
    // They are safe to observe before terminal arbitration because none of
    // them can mutate presentation ownership or session truth.
    observers.presentationRecoveryNotice.observe(
        outcome, hudNoticeAdmission.presentationRecovery);
    observers.trackingRecoveryNotice.observePresentation(
        outcome, hudNoticeAdmission.trackingRecovery);
    observers.trackingTransitionNotice.observePresentation(
        outcome, hudNoticeAdmission.trackingTransition);

    // Exact-step capture cancellation is required only when the target frame
    // was not submitted. Do it while the current FrameLoop is still known to
    // exist, but do not replace/retire any presentation generation here.
    if (desktop == nullptr) {
        return DesktopPresentationStepDisposition::InvalidHostState;
    }
    if (!hostRecoveryRequired || !receipt->queueSubmissionAccepted) {
        reconcileScreenshotCapture(desktop->frameLoop(), observers.screenshotEvidence,
                                   screenshotTargetStep, outcome);
    }

    return hostRecoveryRequired
        ? DesktopPresentationStepDisposition::HostRecoveryRequired
        : DesktopPresentationStepDisposition::Stable;
}

DesktopRecoveryResult beginDesktopPresentationRecovery(
    const FrameReceipt& receipt,
    DesktopPresentationRuntime& desktop,
    DesktopPresentationRecovery& recovery) {
    const DesktopRecoveryResult result = recovery.begin(receipt, desktop);
    reportDesktopRecovery(result, recovery);
    return result;
}

DesktopRecoveryResult advanceDesktopPresentationRecovery(
    std::unique_ptr<DesktopPresentationRuntime>& desktop,
    mgfx::vk::Window& hostWindow,
    DesktopPresentationRecovery& recovery) {
    const DesktopRecoveryResult result = recovery.reconstruct(desktop, hostWindow);
    reportDesktopRecovery(result, recovery);
    return result;
}

void paceDesktopHostStep(
    std::chrono::steady_clock::time_point hostStepStarted,
    const DesktopPresentationRecovery& recovery,
    const std::optional<FrameReceipt>& receipt) {
    if (recovery.pending()) {
        std::this_thread::sleep_until(
            hostStepStarted + DesktopPresentationRecovery::kRetryBackoff);
    } else if (!receipt || !mgfx::vk::frameOutcomeSubmitted(receipt->outcome)) {
        std::this_thread::sleep_until(hostStepStarted + std::chrono::milliseconds(8));
    }
}

}  // namespace mdojo
