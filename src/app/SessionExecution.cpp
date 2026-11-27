#include "app/SessionExecution.h"

#include <cstdio>
#include <utility>

namespace mdojo {

SessionExecution::AdvanceResult SessionExecution::advance(
    double sourceTimeSeconds) {
    // A terminal domain failure cannot consume another canonical sample or
    // recorder frame, even if a caller mistakenly attempts to resume the run.
    m_session.requireActive();
    TrackingPipeline::CaptureResult captureResult = m_tracking.capture(sourceTimeSeconds);

    if (auto* failure = std::get_if<TrackingPipeline::TrackingFailure>(&captureResult)) {
        return *failure;
    }
    if (auto* end = std::get_if<TrackingPipeline::TrackingEnd>(&captureResult)) {
        return *end;
    }

    TrackingPipeline::TrackingSample capture =
        std::get<TrackingPipeline::TrackingSample>(std::move(captureResult));

    // Continuity is evaluated only for admitted canonical evidence. A rejected
    // source candidate therefore cannot perturb movement history or provenance.
    const bool sourceChanged = m_sourceContinuity.observe(capture.frame);
    const bool sourceSegmentChanged =
        sourceChanged || capture.acquisitionContinuityReset;
    const bool continuityBroken = sourceSegmentChanged || capture.replayLoopRestart;
    const TrackingTransitionEffects transition =
        resolveTrackingTransitionEffects(continuityBroken);
    if (transition.reanchorKinematicHistory) {
        // A replay wrap cannot establish physical motion from the previous
        // last pose to the next first pose. Unlike a new acquisition origin,
        // it does not invalidate the user's accumulated navigation mapping.
        m_session.breakKinematicContinuity(sourceSegmentChanged
            ? KinematicContinuityBreak::SourceSegment
            : KinematicContinuityBreak::SampleGap);
    }

    CompletedSessionStep completed = m_session.step(
        capture.simulationTimeSeconds, capture.frame);

    // Snapshot every small mutable fact that presentation may need *after* the
    // domain transaction. The completed step is now a coherent semantic read
    // point: hosts do not need to query TrackingPipeline/SessionRuntime again
    // while projecting this accepted sample.
    CompletedStep result{
        .capture = std::move(capture),
        .transition = transition,
        .session = std::move(completed),
        .completedStepCount = m_session.completedSteps(),
        .recordingFailedAfterCapture = m_tracking.recordingFailed(),
        .guidedReachCalibration = m_tracking.guidedReachCalibrationState(),
        .trackingSourceTransitions = m_sourceContinuity.transitions(),
        .achievementBannerVisible = m_session.achievements().bannerVisible(),
    };
    if (result.achievementBannerVisible) {
        std::snprintf(result.achievementBanner.data(),
                      result.achievementBanner.size(), "%s",
                      m_session.achievements().bannerText());
    }
    return result;
}

}  // namespace mdojo
