#pragma once

// ============================================================================
// [EDUCATIONAL: Transport-Neutral Host Step Admission Spine]
// ----------------------------------------------------------------------------
// Architectural Invariant:
//   Desktop (GLFW/WSI) and Quest (Android/OpenXR) have completely different
//   windowing, event-loop, and swapchain lifecycles, yet both must obey the
//   exact same five-stage authoritative step admission protocol:
//     1. Sample tentative monotonic host clock (`RunStepClock::sample()`). A host
//        preparing time-dependent input may supply that same offer explicitly.
//     2. Attempt one authoritative session advance (`SessionExecution::advance`).
//     3. On `TrackingFailure` or `TrackingEnd`: record terminal state in
//        `SessionRunResult` and abort WITHOUT advancing step-cadence stats.
//     4. On `CompletedStep`: commit accepted-step cadence (`RunStepClock::accept`
//        + `acceptedStepCadenceStats.addFrame`).
//     5. Project the immutable `CompletedStep` into transient visual/audio
//        presentation state (`SessionPresentationState::observe`).
//
// Centralizing this transaction in `admitHostStep()` guarantees that capture
// failures, replay EOFs, or XR suspension can never masquerade as accepted
// simulation cadence on any platform host.
// ============================================================================

#include <optional>
#include <utility>
#include <variant>

#include "app/RunStepClock.h"
#include "app/SessionExecution.h"
#include "app/SessionRunResult.h"
#include "tracking/TrackingPipeline.h"

namespace mdojo {

// One admitted semantic instant and its exact host-clock offer. The host clock
// belongs to presentation/cadence diagnostics, not canonical tracking or rules.
// Returning it avoids a second clock read and keeps every consumer tied to the
// sample accept() committed. Session views still expire before the next step.
struct AdmittedHostStep {
    RunStepClockSample clockSample;
    SessionExecution::CompletedStep completed;
};

template <typename OnFailureFn, typename OnEndFn>
[[nodiscard]] inline std::optional<AdmittedHostStep> admitHostStep(
    SessionExecution& sessionExecution,
    RunStepClock& stepClock,
    SessionRunResult& result,
    const RunStepClockSample& stepClockSample,
    std::optional<double> overrideSourceTimeSeconds,
    OnFailureFn&& onFailure,
    OnEndFn&& onEnd) {
    const double offeredSourceTimeSeconds =
        overrideSourceTimeSeconds.value_or(stepClockSample.sourceTimeSeconds);

    SessionExecution::AdvanceResult advanceResult =
        sessionExecution.advance(offeredSourceTimeSeconds);

    if (const auto* failure =
            std::get_if<TrackingPipeline::TrackingFailure>(&advanceResult)) {
        onFailure(*failure);
        result.failHost(
            OperationalFailureStage::TrackingCapture,
            TrackingPipeline::captureFailureReasonName(failure->reason),
            TrackingPipeline::captureFailureDetailName(*failure));
        return std::nullopt;
    }

    if (const auto* end = std::get_if<TrackingPipeline::TrackingEnd>(&advanceResult)) {
        result.terminationReason = SessionTerminationReason::ReplayComplete;
        onEnd(*end);
        return std::nullopt;
    }

    if (stepClockSample.hasPreviousAccepted) {
        result.acceptedStepCadenceStats.addFrame(
            stepClockSample.secondsSincePreviousAccepted);
    }
    stepClock.accept(stepClockSample);

    return AdmittedHostStep{
        .clockSample = stepClockSample,
        .completed = std::move(std::get<SessionExecution::CompletedStep>(advanceResult)),
    };
}

// Hosts without time-dependent input preparation retain the one-call admission
// path. Both overloads use the same capture/failure/cadence transaction above.
template <typename OnFailureFn, typename OnEndFn>
[[nodiscard]] inline std::optional<AdmittedHostStep> admitHostStep(
    SessionExecution& sessionExecution,
    RunStepClock& stepClock,
    SessionRunResult& result,
    std::optional<double> overrideSourceTimeSeconds,
    OnFailureFn&& onFailure,
    OnEndFn&& onEnd) {
    return admitHostStep(
        sessionExecution, stepClock, result, stepClock.sample(),
        overrideSourceTimeSeconds, std::forward<OnFailureFn>(onFailure),
        std::forward<OnEndFn>(onEnd));
}

}  // namespace mdojo
