#pragma once

// Presentation-only host policy for one completed desktop render attempt.
//
// DesktopRunLoop owns the active-step ordering for native events, tracking,
// session stepping, termination, and draw composition. This narrower seam
// observes renderer facts without changing presentation lifetime. Recovery is
// a distinct later phase so an already-completed durable step gets to resolve
// its normal terminal policy before surface/device ownership is mutated.

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>

#include "app/PresentationFrameReceipt.h"
#include "app/DesktopPresentationRecovery.h"
#include "app/FrameStats.h"
#include "app/PresentationOutcomeSummary.h"
#include "app/PresentationRecoveryNotice.h"
#include "app/ScreenshotEvidence.h"
#include "app/TrackingRecoveryNotice.h"
#include "app/TrackingTransitionNotice.h"
#include "render/DojoHudComposition.h"

namespace mgfx::vk { class Window; }

namespace mdojo {

class DesktopPresentationRuntime;
struct DesktopPresentationRecipe;

// Observation is deliberately lifetime-neutral. It says whether the completed
// renderer attempt asks the host to recover, but it never performs that
// recovery. InvalidHostState is a structural host error; DesktopRunLoop still
// resolves the already-completed session step before promoting it to failure.
enum class DesktopPresentationStepDisposition : std::uint8_t {
    Stable,
    HostRecoveryRequired,
    InvalidHostState,
};

// References make the durable observers explicit at the call site. This is a
// borrowed, synchronous policy input, never another application state owner.
struct DesktopPresentationStepObservers {
    PresentationOutcomeSummary& presentation;
    PresentationRecoveryNotice& presentationRecoveryNotice;
    TrackingRecoveryNotice& trackingRecoveryNotice;
    TrackingTransitionNotice& trackingTransitionNotice;
    ScreenshotEvidence& screenshotEvidence;
    SubmittedFrameStats& submittedFrameStats;
    SubmittedFramePhaseStats& submittedFramePhaseStats;
    FrameAttemptTimingStats& frameAttemptTimingStats;
};

// Consume this host step's optional renderer attempt without replacing a
// surface, retiring a device island, or constructing a candidate generation.
// A suspended generation has no receipt rather than replaying the fault that
// retired it. Normal session termination is resolved after this observation.
[[nodiscard]] DesktopPresentationStepDisposition observeDesktopPresentationStep(
    const std::optional<FrameReceipt>& receipt,
    DesktopPresentationRuntime* desktop,
    DesktopPresentationStepObservers observers,
    bool screenshotTargetStep,
    const DojoHudNoticeAdmission& hudNoticeAdmission,
    bool hasAcceptedCadenceSample,
    double acceptedStepSeconds);

// Admit one observed recovery fault only after normal durable termination has
// said the run needs another step. This may replace a native surface or retire
// the current device island, but it never repeats capture/gameplay work.
[[nodiscard]] DesktopRecoveryResult beginDesktopPresentationRecovery(
    const FrameReceipt& receipt,
    DesktopPresentationRuntime& desktop,
    DesktopPresentationRecovery& recovery);

// Candidate construction is a host operation. It is separate from both
// receipt observation and fault admission so DesktopRunLoop preserves:
// completed session step -> observe presentation -> termination -> recovery.
[[nodiscard]] DesktopRecoveryResult advanceDesktopPresentationRecovery(
    std::unique_ptr<DesktopPresentationRuntime>& desktop,
    mgfx::vk::Window& hostWindow,
    DesktopPresentationRecovery& recovery);

// Successful submissions leave cadence to the selected present mode. Only
// suspended/recovery/non-submitted host steps receive bounded backoff.
void paceDesktopHostStep(
    std::chrono::steady_clock::time_point hostStepStarted,
    const DesktopPresentationRecovery& recovery,
    const std::optional<FrameReceipt>& receipt);

}  // namespace mdojo
