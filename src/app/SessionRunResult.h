#pragma once

// Value-only receipt produced by an active session host and consumed by the
// terminal finalization boundary.
//
// The type deliberately owns no tracking/gameplay/presentation resources. A
// desktop host can destroy or reconstruct its GPU island before returning this
// value, and the Quest/OpenXR presentation host can publish the same bounded
// app-level facts without depending on DesktopRunLoop itself.

#include <optional>

#include "app/AmbientProbe.h"
#include "app/DesktopTimedTest.h"
#include "app/FrameStats.h"
#include "app/GfxProfileReport.h"
#include "app/GraphicsQualityControl.h"
#include "app/OperationalFailure.h"
#include "app/PresentationOutcomeSummary.h"
#include "app/PresentationRetirement.h"
#include "app/ScreenshotEvidence.h"
#include "mgfx/vk/XRFrameReceipt.h"
#include "render/DojoSceneAssetStatus.h"
#include "session/SessionTermination.h"
#include "session/TrackingSourceContinuity.h"

namespace mdojo {

struct SessionRunResult {
    explicit SessionRunResult(int screenshotTargetFrame,bool timed=false)
        : screenshotEvidence(screenshotTargetFrame,timed) {}

    // Publish the cause and terminal flags together. Failure text is copied
    // before a native receipt/exception expires; later cleanup cannot replace
    // the first cause. This is a cold value update, not another run controller.
    void failHost(OperationalFailureStage stage, const char* message,
                  const char* detail = nullptr,
                  OperationalResultKind kind = OperationalResultKind::None,
                  std::int32_t code = 0, std::uint32_t nativeStage = 0) noexcept {
        firstOperationalFailure.record(stage, message, detail, kind, code, nativeStage);
        hostFailure = true;
        terminationReason = SessionTerminationReason::HostFailure;
    }

    // Retirement is evidence about cleanup, never a new durable termination.
    // Retain the first retirement failure across repeated observations. A later
    // successful cleanup cannot erase it or relabel its phase. Detail is copied
    // immediately into first-cause evidence; no borrowed diagnostics escape.
    void recordPresentationRetirement(std::int32_t nativeResult,
                                      const char* detail = nullptr) noexcept {
        if (presentationRetirement.failed()) return;
        presentationRetirement = makePresentationRetirementReceipt(nativeResult);
        if (presentationRetirement.failed()) {
            firstOperationalFailure.record(OperationalFailureStage::PresentationRetirement,
                "presentation retirement failed", detail,
                OperationalResultKind::Vulkan, presentationRetirement.nativeResult);
        }
    }

    // Closing a frame during exception unwinding must not outrank the original
    // exception's first cause. Retain a handle-free copy now; normal flow can
    // publish immediately, while unwinding defers until after the outer catch.
    void retainXRFrameFailure(const mgfx::vk::XRFrameReceipt& receipt) noexcept {
        if (!xrFrameFailure && receipt.failed()) xrFrameFailure = receipt;
    }

    void publishXRFrameFailure() noexcept {
        if (!xrFrameFailure) return;
        firstOperationalFailure.record(
            OperationalFailureStage::SessionExecution, "OpenXR frame failed",
            nullptr, OperationalResultKind::OpenXR, xrFrameFailure->nativeResult,
            static_cast<std::uint32_t>(xrFrameFailure->failureStage));
    }

    SessionTerminationReason terminationReason = SessionTerminationReason::WindowClosed;
    bool hostFailure = false;
    OperationalFailure firstOperationalFailure{};
    DojoSceneAssetStatus sceneAssets{};
    PresentationOutcomeSummary presentation{};
    // Terminal capture-drain/island teardown is operational evidence only. It can
    // fail the process exit without rewriting the already-resolved session
    // termination reason or invalidating durable progression by itself.
    PresentationRetirementReceipt presentationRetirement{};
    // Operational evidence only: even a failed last xrEndFrame must not rewrite
    // a completed gameplay/replay termination. Quest still fails process status.
    std::optional<mgfx::vk::XRFrameReceipt> xrFrameFailure;
    TrackingSourceContinuity sourceContinuity{};
    ScreenshotEvidence screenshotEvidence;
    DesktopTimedTestReceipt desktopTimedTest{};
    // Diagnostic-only copied admission fact; neither gameplay nor timing policy.
    bool automationCaptureAfterProfileWindow = false;
    // Presentation-only request/effective provenance. This value owns no GPU
    // resources and survives presentation-island reconstruction.
    GraphicsQualityControlSnapshot graphicsQuality{};
    // Terminal effective value for the active presentation generation. This is
    // resolved from the run's requested diagnostic and final effective public
    // graphics selection; finalization never replays startup quality policy.
    AmbientProbe effectiveMeshAmbientProbe = AmbientProbe::Stable;

    // Cadence between authoritative CompletedStep admissions. Suspended XR
    // iterations, replay EOF without a sample, and failed captures do not enter
    // this statistic; RunStepClock owns that definition on every host.
    FrameStats acceptedStepCadenceStats{};
    SubmittedFrameStats submittedFrameStats{};
    SubmittedFramePhaseStats submittedFramePhaseStats{};
    FrameAttemptTimingStats frameAttemptTimingStats{};
    GfxProfileWindow gfxProfile{};
    GfxProfileSeries gfxProfileSeries{};
    GfxProfileMetadata gfxProfileMetadata{};
    bool gfxProfileTerminalReportAttempted = false;
    bool gfxProfileReportPublished = false;
};

}  // namespace mdojo
