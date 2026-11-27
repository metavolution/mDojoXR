#pragma once

// App-side bridge for a one-shot presentation capture. ScreenshotEvidence is
// intentionally a plain terminal-state machine; this helper owns the mGFX
// readback interaction and PPM publication so DesktopRunLoop can keep the
// active transaction explicit: capture -> rules -> presentation -> frame outcome.

#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "app/ScreenshotEvidence.h"
#include "mgfx/vk/FrameLoop.h"
#include "render/ScreenshotWriter.h"

namespace mdojo {

inline const char* screenshotCaptureAdmissionDetail(mgfx::vk::CaptureAdmission admission) noexcept {
    switch (admission) {
        case mgfx::vk::CaptureAdmission::Accepted: return "awaiting-readback";
        case mgfx::vk::CaptureAdmission::Busy: return "admission-busy";
        case mgfx::vk::CaptureAdmission::Closed: return "admission-closed";
        case mgfx::vk::CaptureAdmission::Invalid: return "admission-invalid";
    }
    return "admission-rejected";
}

inline const char* screenshotCaptureFailureDetail(const mgfx::vk::CaptureOutcome& outcome) noexcept {
    if (outcome.status == mgfx::vk::CaptureStatus::Cancelled) return "cancelled";
    switch (outcome.readbackIssue) {
        case mgfx::vk::CaptureReadbackIssue::None: return "readback-failed";
        case mgfx::vk::CaptureReadbackIssue::ZeroExtent: return "zero-extent";
        case mgfx::vk::CaptureReadbackIssue::UnsupportedXr: return "unsupported-xr";
        case mgfx::vk::CaptureReadbackIssue::MissingTransferSource: return "missing-transfer-source";
        case mgfx::vk::CaptureReadbackIssue::UnsupportedFormat: return "unsupported-format";
        case mgfx::vk::CaptureReadbackIssue::SizeOverflow: return "capture-size-overflow";
        case mgfx::vk::CaptureReadbackIssue::AllocationFailed: return "allocation-failed";
    }
    return "readback-failed";
}

// Translate one terminal mGFX readback outcome into app-owned evidence state.
// Shared validation and input binding for both sync and off-thread completion.
inline bool validateAndBindScreenshotCapture(ScreenshotEvidence& evidence,
                                             const mgfx::vk::CaptureOutcome& outcome) {
    // Terminal evidence also closes filesystem admission. A late/duplicate
    // completion must not write pixels after a skip, failure or publication.
    if (!evidence.awaitingCompletion()) return false;
    if (outcome.status != mgfx::vk::CaptureStatus::Completed) {
        evidence.markReadbackFailure(
            outcome.status == mgfx::vk::CaptureStatus::Cancelled,
            screenshotCaptureFailureDetail(outcome));
        return false;
    }
    const auto* stamp = evidence.captureStamp();
    // Completion is meaningful only for a readback recorded by a submitted
    // frame. This guard applies to every presentation, including plain mono
    // and diagnostic captures with no optional world identity.
    if (!outcome.submitted) {
        evidence.markReadbackFailure(false, "unsubmitted-capture");
        return false;
    }
    
    if (stamp && stamp->room03b2Capture &&
        (!stamp->room03b2Capture->hasRenderedTime() || !stamp->room03b2Capture->renderedTimeValid())) {
        evidence.markReadbackFailure(false, "missing-render-time");
        return false;
    }
    if (stamp && stamp->room03bCapture &&
        (!outcome.submitted || !stamp->room03bCapture->hasRenderedTime() || !stamp->room03bCapture->renderedTimeValid())) {
        evidence.markReadbackFailure(false, "missing-render-time");
        return false;
    }
    const mgfx::vk::CaptureResult& image = outcome.image;
    if (outcome.viewInputs.known && (!outcome.viewInputs.valid() ||
        outcome.viewInputs.viewCount != outcome.workload.views)) {
        evidence.markReadbackFailure(false, "invalid-recorded-view-inputs");
        return false;
    }
    if (outcome.submitted && outcome.workload.renderRecipe.outputColorFormat ==
            static_cast<std::uint32_t>(image.format)) {
        evidence.bindCompletedRenderInputs({outcome.workload, image.width, image.height, outcome.viewInputs});
    }
    return true;
}

// Synchronous completion for tests and callers that retain immediate completion semantics.
inline void completeScreenshotCapture(ScreenshotEvidence& evidence,
                                      const mgfx::vk::CaptureOutcome& outcome,
                                      const std::string& path) {
    if (!validateAndBindScreenshotCapture(evidence, outcome)) return;
    const mgfx::vk::CaptureResult& image = outcome.image;
    const bool bgra = image.format == VK_FORMAT_B8G8R8A8_SRGB ||
                      image.format == VK_FORMAT_B8G8R8A8_UNORM;
    ScreenshotPublicationReceipt receipt;
    const bool published = writeScreenshotPpm(
        path, image.width, image.height, image.pixels, bgra, &receipt);
    evidence.markPublication(published, image.width, image.height, receipt);
}

// Asynchronous completion for real-time frame loops: copies readback pixels
// on the caller thread (~1.5 ms) and offloads PPM encoding and disk I/O to a
// worker thread so live rendering is never stalled.
inline void completeScreenshotCaptureAsync(ScreenshotEvidence& evidence,
                                           const mgfx::vk::CaptureOutcome& outcome,
                                           const std::string& path) {
    if (!validateAndBindScreenshotCapture(evidence, outcome)) return;
    const mgfx::vk::CaptureResult& image = outcome.image;
    const bool bgra = image.format == VK_FORMAT_B8G8R8A8_SRGB ||
                      image.format == VK_FORMAT_B8G8R8A8_UNORM;
    const bool sizeOverflow = image.height > 0 &&
        static_cast<std::size_t>(image.width) > std::numeric_limits<std::size_t>::max() / 4u / static_cast<std::size_t>(image.height);
    if (image.width == 0 || image.height == 0 || image.pixels == nullptr || sizeOverflow) {
        ScreenshotPublicationReceipt receipt;
        const bool published = writeScreenshotPpm(
            path, image.width, image.height, image.pixels, bgra, &receipt);
        evidence.markPublication(published, image.width, image.height, receipt);
        return;
    }
    const std::size_t byteCount = static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 4u;
    std::vector<std::uint8_t> pixelCopy(byteCount);
    std::memcpy(pixelCopy.data(), image.pixels, byteCount);
    evidence.beginAsyncPublication(
        [path, width = image.width, height = image.height, bgra, pixels = std::move(pixelCopy)]()
            -> ScreenshotEvidence::AsyncPublicationResult {
            ScreenshotPublicationReceipt receipt;
            const bool published = writeScreenshotPpm(
                path, width, height, pixels.data(), bgra, &receipt);
            return ScreenshotEvidence::AsyncPublicationResult{
                .published = published,
                .width = width,
                .height = height,
                .receipt = published && receipt.valid() ? std::make_optional(receipt) : std::nullopt,
            };
        });
}


// Keep exact-step/one-shot admission independent of native queue ownership.
// Comparing the preceding count avoids addition overflow or signed narrowing.
[[nodiscard]] inline bool screenshotCaptureRequestEligible(
    const ScreenshotEvidence& evidence, int targetFrame,
    std::uint32_t completedBeforeStep) noexcept {
    return evidence.status() == ScreenshotEvidenceStatus::Scheduled && targetFrame > 0 &&
           completedBeforeStep == static_cast<std::uint32_t>(targetFrame - 1);
}

// Quest automation calls this only after an admitted completed step. A reached
// target closes now if it cannot render or lacks the required profiling facts;
// true grants permission to build provenance and attempt native admission.
// The existing evidence value remains the only one-shot state owner.
[[nodiscard]] inline bool prepareQuestScreenshotCapture(
    ScreenshotEvidence& evidence, int targetFrame, std::uint32_t completedSteps,
    bool shouldRender, bool profileWindowReady, bool profileSeriesReady) {
    if (completedSteps == 0 ||
        !screenshotCaptureRequestEligible(evidence, targetFrame, completedSteps - 1u)) return false;
    if (!shouldRender) {
        evidence.markTargetFrameSkipped();
        return false;
    }
    if (!profileWindowReady || !profileSeriesReady) {
        evidence.markAdmission(false, {}, "profile-window-not-ready");
        return false;
    }
    return true;
}

// Pure admission preparation; no native queue may be touched on failure.
[[nodiscard]] inline bool prepareCapturePresentationSample(
    PresentationCaptureStamp& stamp, std::uint32_t completedStep,
    std::optional<float> presentationTime) {
    stamp.presentationSample.reset();
    const bool timedWorld = false;
    
    if (stamp.room03b2Capture) {
        stamp.room03b2Capture->presentationTimeSeconds.reset();
        stamp.room03b2Capture->windUniformTimeSeconds.reset();
    }
    if (stamp.room03bCapture) {
        stamp.room03bCapture->presentationTimeSeconds.reset();
        stamp.room03bCapture->windUniformTimeSeconds.reset();
    }
    if (stamp.room03mCapture) stamp.room03mCapture->frameIndex.reset();
    if (stamp.room04x1Capture) stamp.room04x1Capture->offsets.reset();
    if (stamp.room03aAnimationSha256.empty() && !stamp.room03mCapture && !stamp.room04x1Capture && !stamp.room03b2Capture && !stamp.room03bCapture && !timedWorld)
        return stamp.valid();
    if ((stamp.room03mCapture || stamp.room04x1Capture || stamp.room03b2Capture || stamp.room03bCapture || timedWorld) && !stamp.valid()) return false;
    const CapturePresentationSample sample{completedStep, presentationTime.value_or(-1.f)};
    if (!sample.valid() || (timedWorld && sample.seconds>1099511627776.0f)) return false;
    stamp.presentationSample = sample;
    if (stamp.room03mCapture) {
        auto& r = *stamp.room03mCapture;
        r.frameIndex = static_cast<std::uint32_t>(room03mCodeFrame(sample.seconds, r.framesPerSecond, r.codeFrameCount));
    }
    if (stamp.room04x1Capture) {
        std::array<float, 3> offsets{};
        for (unsigned i = 0; i < 3; ++i) offsets[i] = mgfx::proc2a::starStreamOffset(sample.seconds, i);
        stamp.room04x1Capture->offsets = offsets;
    }
    return (!stamp.room03mCapture && !stamp.room04x1Capture && !stamp.room03b2Capture && !stamp.room03bCapture && !timedWorld) || stamp.valid();
}

// Request only the named upcoming simulation step. The callback captures no
// session/tracking state, so asynchronous readback cannot outlive borrowed
// presentation data or relabel a later frame as the requested one.
inline bool requestScreenshotCapture(mgfx::vk::FrameLoop& loop,
                                     ScreenshotEvidence& evidence,
                                     int targetFrame,
                                     std::uint32_t completedBeforeStep,
                                     const std::string& path,
                                     PresentationCaptureStamp captureStamp,
                                     std::optional<float> presentationTime = std::nullopt) {
    // Check before touching the native queue, not merely in markAdmission:
    // a terminal one-shot request must never create another callback or image.
    if (!screenshotCaptureRequestEligible(evidence, targetFrame, completedBeforeStep)) return false;

    // Recorded inputs must come from the callback's own completed submission.
    captureStamp.captureRenderInputs.reset();
    if (!prepareCapturePresentationSample(captureStamp, completedBeforeStep + 1u, presentationTime)) {
        evidence.markAdmission(false, {}, "invalid-presentation-time");
        return true;
    }

    const mgfx::vk::CaptureAdmission admission = loop.requestCaptureOutcome(
        [path, &evidence](const mgfx::vk::CaptureOutcome& outcome) {
            completeScreenshotCaptureAsync(evidence, outcome, path);
        });
    evidence.markAdmission(admission == mgfx::vk::CaptureAdmission::Accepted,
                           std::move(captureStamp),
                           screenshotCaptureAdmissionDetail(admission));
    return true;
}

// A queued readback must not drift onto a later submitted frame if this
// requested frame was skipped. The FrameLoop owns cancellation; this helper
// only translates the result into app evidence truth.
inline bool screenshotCaptureRequiresCancellation(const ScreenshotEvidence& evidence,
                                                  bool targetStep,
                                                  mgfx::vk::FrameOutcome outcome) noexcept {
    return targetStep && evidence.awaitingCompletion() &&
           !mgfx::vk::frameOutcomeSubmitted(outcome);
}

inline void reconcileScreenshotCapture(mgfx::vk::FrameLoop& loop,
                                       ScreenshotEvidence& evidence,
                                       bool targetStep,
                                       mgfx::vk::FrameOutcome outcome) {
    if (screenshotCaptureRequiresCancellation(evidence, targetStep, outcome)) {
        evidence.markTargetFrameSkipped();
        loop.cancelCaptures();
    }
}

}  // namespace mdojo
