#pragma once

// Presentation-neutral authoritative execution seam for one active research session.
//
// A host (desktop today, OpenXR presentation later) is responsible for native
// events and source-specific input preparation. Once it asks to advance the
// run, this class owns the only legal durable transaction:
//
//   tracking capture -> source continuity -> exactly one SessionRuntime step
//
// Presentation is deliberately absent. A renderer may skip, suspend, fail, or
// rebuild after a CompletedStep without changing what was admitted here.
// Keeping this transaction in one small object makes the central invariant
// difficult to violate and gives future desktop/XR/headless hosts a reusable
// execution core without introducing a generic scheduler/framework.

#include <array>
#include <cstdint>
#include <variant>

#include "app/RunTermination.h"
#include "app/SessionRuntime.h"
#include "session/TrackingSourceContinuity.h"
#include "session/TrackingTransitionEffects.h"
#include "tracking/DesktopInputState.h"
#include "tracking/TrackingPipeline.h"

namespace mdojo {

class SessionExecution {
public:
    struct CompletedStep {
        TrackingPipeline::TrackingSample capture;
        TrackingTransitionEffects transition;
        CompletedSessionStep session;

        // Frozen post-transaction facts. Hosts use these instead of querying
        // mutable authorities again when resolving termination/presentation
        // policy. The count is the authoritative SessionRuntime count after
        // this step; recorder failure is sampled after capture admitted it.
        std::uint32_t completedStepCount = 0;
        bool recordingFailedAfterCapture = false;

        // Small post-transaction read facts that may change during capture or
        // SessionRuntime::step(). Freezing them here prevents presentation from
        // reaching back into mutable authorities and accidentally observing a
        // state from a different semantic instant. These are copied values, not
        // presentation ownership.
        GuidedReachCalibrationState guidedReachCalibration{};
        std::uint32_t trackingSourceTransitions = 0;
        bool achievementBannerVisible = false;
        std::array<char, 64> achievementBanner{};

        [[nodiscard]] const char* achievementBannerText() const noexcept {
            return achievementBannerVisible ? achievementBanner.data() : nullptr;
        }

        // Termination facts belong to the completed authoritative transaction,
        // not to a platform host. Centralizing this projection here keeps
        // desktop, Quest, and future headless hosts from subtly disagreeing
        // about which post-step values define the same durable instant.
        [[nodiscard]] RunTerminationFacts terminationFacts() const noexcept {
            return {
                .completedFrames = completedStepCount,
                .simulationTimeSeconds = session.sourceElapsedSeconds,
                .recordingFailed = recordingFailedAfterCapture,
                .replayCompleteAfterSample = capture.endAfterSample.has_value(),
                .gameplayComplete = session.view.runComplete,
            };
        }
    };

    using AdvanceResult = std::variant<
        CompletedStep,
        TrackingPipeline::TrackingEnd,
        TrackingPipeline::TrackingFailure>;

    SessionExecution(TrackingPipeline& tracking, SessionRuntime& session)
        : m_tracking(tracking), m_session(session) {}

    // Desktop input remains source-specific preparation. It is intentionally
    // separate from advance(): updating host controls can never advance
    // canonical time or gameplay by itself.
    void setDesktopInput(const DesktopInputState& input) {
        m_tracking.setDesktopInput(input);
    }

    // Attempt one authoritative run step. The completed read model is identical
    // across desktop/XR/headless hosts; presentation policy is applied only after
    // this transaction. End/failure outcomes contain no
    // CompletedSessionStep, so downstream hosts cannot accidentally project a
    // default or previously cached domain state as a newly accepted sample.
    [[nodiscard]] AdvanceResult advance(double sourceTimeSeconds);
    [[nodiscard]] BasicTrainingRequest requestBasicTraining(const BasicTrainingPolicy& policy) {
        return m_session.requestBasicTraining(policy);
    }

    [[nodiscard]] std::uint32_t completedSteps() const noexcept {
        return m_session.completedSteps();
    }
    [[nodiscard]] const TrackingSourceContinuity& sourceContinuity() const noexcept {
        return m_sourceContinuity;
    }

private:
    TrackingPipeline& m_tracking;
    SessionRuntime& m_session;
    TrackingSourceContinuity m_sourceContinuity;
};

}  // namespace mdojo
