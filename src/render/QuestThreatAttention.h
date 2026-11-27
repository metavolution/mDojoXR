#pragma once

// Quest research-HUD attention, not combat prediction or a gameplay authority.
// One host-owned, fixed-size presenter observes completed accepted-step facts.
// The instantaneous Mixed threat projection can flip its "bolt first" versus
// "dash first" label when the head or estimated approach times move slightly.
// If BOTH threats are still geometrically near, hand off through "both near"
// until the new ordering has remained stable for a short accepted-time window.
// A disappearing threat, loss of projection, tracking/source interruption, or
// incompatible exercise changes the warning IMMEDIATELY; never retain a stale
// specific warning to make the display look smooth.
//
// The state is transient host presentation. It never writes a recording,
// influences scheduling/collision, or allocates on the frame path.

#include <cmath>
#include <cstdint>

#include "gameplay/BasicTrainingPolicy.h"
#include "render/QuestMixedThreatReadability.h"

namespace mdojo {

struct QuestThreatAttentionView {
    QuestMixedThreatReadability assessment{};
    QuestMixedThreatPriority priority = QuestMixedThreatPriority::BroadWarning;
    // False allows standalone pure HUD composition to retain its preexisting
    // instantaneous fallback without depending on a host attention controller.
    bool supplied = false;
};

class QuestThreatAttention {
public:
    static constexpr double kPriorityDwellSeconds = 0.16;
    static constexpr double kMaxAcceptedGapSeconds = 0.12;

    void reset() noexcept { *this = QuestThreatAttention{}; }

    [[nodiscard]] QuestThreatAttentionView observe(
        const SessionReadView& session, const TrackingFrame& tracking,
        double acceptedSeconds, bool sourceContinuous,
        bool recordingFailed) noexcept {
        QuestThreatAttentionView result;
        result.supplied = true;
        const bool research = session.basicTraining.available &&
            session.basicTraining.meleeAvailable &&
            session.basicTraining.policy.exercise != BasicExercise::Deflection;
        if (!research || !sourceContinuous || recordingFailed ||
            !std::isfinite(acceptedSeconds) || acceptedSeconds < 0.0) {
            reset();
            return result;
        }

        const BasicExercise exercise = session.basicTraining.policy.exercise;
        if (m_initialized && exercise != m_exercise) reset();
        const bool clockContinuous = !m_initialized ||
            (acceptedSeconds > m_lastSeconds &&
             acceptedSeconds - m_lastSeconds <= kMaxAcceptedGapSeconds);
        if (!clockContinuous) {
            // The accepted source time has jumped/stalled. Do not keep a
            // previous threat or advertise a fresh "near" extrapolation across
            // that gap. Re-anchor on the next admitted step.
            reset();
            return result;
        }

        result.assessment = assessQuestMixedThreats(session.combat, tracking);
        const QuestMixedThreatPriority requested =
            chooseQuestMixedThreatPriority(result.assessment);
        m_lastSeconds = acceptedSeconds;
        m_exercise = exercise;
        if (!m_initialized) {
            m_initialized = true;
            m_presented = requested;
            result.priority = requested;
            return result;
        }

        // Only a switch in which *both* geometrically near threats remain
        // active is eligible for hysteresis. A lone newly urgent attack and a
        // lost/invalid projection always change the warning immediately.
        const bool twoNear = result.assessment.projectionAvailable &&
            result.assessment.boltNear && result.assessment.dashNear;
        if (!twoNear || requested == QuestMixedThreatPriority::BroadWarning ||
            requested == QuestMixedThreatPriority::BothNear) {
            m_presented = requested;
            m_candidate = requested;
            m_candidateSince = acceptedSeconds;
            result.priority = requested;
            return result;
        }
        if (requested == m_presented) {
            m_candidate = requested;
            m_candidateSince = acceptedSeconds;
            result.priority = requested;
            return result;
        }
        if (requested != m_candidate) {
            m_candidate = requested;
            m_candidateSince = acceptedSeconds;
        }
        if (acceptedSeconds - m_candidateSince >= kPriorityDwellSeconds) {
            m_presented = requested;
            result.priority = requested;
        } else {
            // Showing BOTH, instead of retaining the old single winner,
            // is fail-safe for concurrent threats during the handoff.
            result.priority = QuestMixedThreatPriority::BothNear;
        }
        return result;
    }

private:
    bool m_initialized = false;
    BasicExercise m_exercise = BasicExercise::Deflection;
    QuestMixedThreatPriority m_presented = QuestMixedThreatPriority::BroadWarning;
    QuestMixedThreatPriority m_candidate = QuestMixedThreatPriority::BroadWarning;
    double m_candidateSince = 0.0;
    double m_lastSeconds = 0.0;
};

} // namespace mdojo
