#pragma once

// SessionPresentationState — shared transient projection of one completed
// authoritative session step.
//
// SessionExecution owns durable truth. Desktop and Quest then need the same
// presentation-only temporal work: reset histories at a continuity boundary,
// evolve the saber trail and impact pool, derive transient presentation edges,
// and project completed/derived cues to backend-neutral audio. Keeping that
// transaction here prevents platform hosts from drifting as feedback grows while
// deliberately stopping short of a generic frame scheduler or renderer layer.
//
// Data flow:
//   SessionExecution::CompletedStep
//       -> reset/update presentation-only histories
//       -> PresentationFeedbackFrame + SpatialCoachingIntent derivation
//       -> sink-specific audio projection
//       -> SessionPresentationFrame (borrowed durable facts + copied transient facts)
//
// The returned frame borrows the CompletedStep passed to observe(). Callers must
// consume those borrowed members synchronously before the enclosing AdvanceResult
// is destroyed. `tracking` also borrows this state and is replaced by the next
// observe() call. `feedback` and `spatialCoaching` are copied value state.

#include <glm/glm.hpp>

#include "app/PresentationFeedback.h"
#include "app/SessionExecution.h"
#include "audio/AudioEngine.h"
#include "render/GameplayImpactFx.h"
#include "render/SaberTrail.h"
#include "render/SpatialCoachingIntent.h"

namespace mdojo {

struct SessionPresentationFrame {
    const TrackingFrame& tracking;
    const CompletedSessionStep& completed;
    const SessionReadView& session;
    const SessionSnapshot& snapshot;
    PresentationFeedbackFrame feedback{};
    SpatialCoachingIntent spatialCoaching{};
};

class SessionPresentationState {
public:
    [[nodiscard]] SessionPresentationFrame observe(
        const SessionExecution::CompletedStep& step,
        audio::AudioEngine& audio) & {
        const CompletedSessionStep& completed = step.session;
        const SessionReadView& session = completed.view;
        m_playerTracking = trackingInPlayerWorld(step.capture.frame, session.worldFromTracking);

        // This transition comes from an admitted source/acquisition boundary,
        // not merely the clock's sample gap. Drop old-origin camera/audio pose
        // before observing the new segment; a brief dropout keeps trusted pose.
        if (step.transition.resetPresentationHistory) {
            m_feedback.resetHeadPose();
            m_feedback.resetTrackingResume();
        }

        if (step.transition.resetPresentationHistory ||
            completed.kinematicContinuityBroken) {
            resetTemporalHistory();
        }

        m_saberTrail.observe(
            session.saber, session.saberValid, completed.rulesDeltaSeconds);
        m_impactFx.advance(completed.rulesDeltaSeconds);
        m_impactFx.observe(session);

        const PresentationFeedbackFrame feedback = m_feedback.observe(
            session, m_playerTracking, step.guidedReachCalibration,
            completed.continuousSampleDeltaSeconds, completed.rulesDeltaSeconds);
        m_feedback.submitAudio(audio, session, feedback);
        const SpatialCoachingIntent spatialCoaching =
            composeSpatialCoachingIntent(session);

        return SessionPresentationFrame{
            .tracking = m_playerTracking,
            .completed = completed,
            .session = session,
            .snapshot = completed.snapshot,
            .feedback = feedback,
            .spatialCoaching = spatialCoaching,
        };
    }

    // The returned frame borrows both the step and this presentation state.
    // Reject temporaries at the API boundary; they would be destroyed before
    // a caller could safely consume the returned references.
    SessionPresentationFrame observe(SessionExecution::CompletedStep&&,
                                     audio::AudioEngine&) & = delete;
    SessionPresentationFrame observe(const SessionExecution::CompletedStep&&,
                                     audio::AudioEngine&) & = delete;

    void resetTemporalHistory() noexcept {
        m_saberTrail.reset();
        m_impactFx.reset();
    }

    [[nodiscard]] const SaberTrail& saberTrail() const noexcept {
        return m_saberTrail;
    }

    [[nodiscard]] const GameplayImpactFx& impactFx() const noexcept {
        return m_impactFx;
    }

private:
    TrackingFrame m_playerTracking{};
    PresentationFeedback m_feedback;
    SaberTrail m_saberTrail;
    GameplayImpactFx m_impactFx;
};

}  // namespace mdojo
