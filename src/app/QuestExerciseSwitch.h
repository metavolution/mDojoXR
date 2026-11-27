#pragma once

// Quest-only operator intent, NOT gameplay authority. A deliberate live Touch
// right-A hold asks the existing BasicTrainingState transaction to switch to
// the next admitted exercise. The caller must submit the returned policy via
// SessionExecution::requestBasicTraining after the completed step. Replayed
// controller bits never enter this controller and it never mutates recordings.
//
// This pure, fixed-size value owner is intentionally outside the renderer and
// the XR action map. A missing/untracked A button simply offers no gesture.

#include <cmath>
#include <cstdint>
#include <optional>

#include "gameplay/BasicTrainingState.h"
#include "render/QuestExerciseControlView.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

class QuestExerciseSwitch {
public:
    static constexpr double kHoldSeconds = 1.10;
    // A suspended compositor/source gap cannot count as continuous button hold.
    static constexpr double kMaxAcceptedIntervalSeconds = 0.10;
    static constexpr double kNoticeSeconds = 1.8;

    void reset() noexcept { *this = QuestExerciseSwitch{}; }

    // continuous is the *completed* session's accepted source-continuity fact.
    // Requires both live capture provenance and the literal LiveXR source kind,
    // as well as trustworthy headset/saber-hand tracking. Basic's own request
    // and safe-commit policy remains the authority for the eventual transition.
    [[nodiscard]] std::optional<BasicTrainingPolicy> observe(
        const TrackingFrame& tracking,
        const BasicTrainingModel& basic,
        double acceptedSeconds,
        bool captureLive,
        bool continuous,
        bool recordingFailed,
        bool recovering,
        bool interactionPaused) noexcept {
        const bool admitted = captureLive && continuous && !recordingFailed &&
            std::isfinite(acceptedSeconds) && acceptedSeconds >= 0.0 &&
            tracking.sourceKind == static_cast<std::uint8_t>(TrackingSourceKind::LiveXR) &&
            tracking.headsetTracked != 0 && tracking.rightControllerTracked != 0 &&
            basic.available && basic.meleeAvailable && basic.mixedAvailable &&
            !basic.pending && !recovering && !interactionPaused;
        if (!admitted) {
            clearButtonState();
            return std::nullopt;
        }

        const bool down = (tracking.rightController.buttons & ControllerButton::Primary) != 0;
        if (!m_primed) {
            // Never interpret an A button held during startup, a tracking
            // outage or a reconstructed XrSession as a fresh press.
            m_primed = true;
            m_buttonWasDown = down;
            m_lastAcceptedSeconds = acceptedSeconds;
            return std::nullopt;
        }

        const double elapsed = acceptedSeconds - m_lastAcceptedSeconds;
        m_lastAcceptedSeconds = acceptedSeconds;
        if (!std::isfinite(elapsed) || elapsed < 0.0 ||
            elapsed > kMaxAcceptedIntervalSeconds) {
            // Prime from the current button state after a discontinuity.
            m_buttonWasDown = down;
            m_holding = false;
            m_holdSeconds = 0.0;
            m_fired = false;
            return std::nullopt;
        }

        const bool pressed = down && !m_buttonWasDown;
        m_buttonWasDown = down;
        if (!down) {
            m_holding = false;
            m_holdSeconds = 0.0;
            m_fired = false;
            return std::nullopt;
        }
        if (pressed) {
            m_holding = true;
            m_holdSeconds = 0.0;
            m_fired = false;
        }
        if (!m_holding || m_fired) return std::nullopt;

        m_holdSeconds += pressed ? 0.0 : elapsed;
        if (m_holdSeconds < kHoldSeconds) return std::nullopt;
        m_holding = false;
        m_fired = true; // one request maximum until the button is released

        BasicTrainingPolicy requested = basic.policy;
        requested.exercise = nextQuestResearchExercise(basic.policy.exercise);
        // Preserve the selected sector, azimuth and stable encounter seed;
        // this is a change of exercise, not a replacement of the authored
        // spatial training recipe.
        return requested;
    }

    // Feedback is host presentation only. The BasicTrainingSummary, not this
    // transient receipt, records the durable queued/rejected/committed facts.
    void noteRequest(BasicTrainingRequest result, BasicExercise target,
                     double acceptedSeconds) noexcept {
        m_notice = result != BasicTrainingRequest::None;
        m_request = result;
        m_target = target;
        m_noticeUntilSeconds = acceptedSeconds + kNoticeSeconds;
    }

    [[nodiscard]] QuestExerciseSwitchView view(const BasicTrainingModel& basic,
                                               double acceptedSeconds) const noexcept {
        QuestExerciseSwitchView result;
        result.enabled = basic.available && basic.meleeAvailable && basic.mixedAvailable;
        if (!result.enabled) return result;
        result.holding = m_holding;
        result.holdProgress01 = static_cast<float>(
            m_holdSeconds >= kHoldSeconds ? 1.0 : m_holdSeconds / kHoldSeconds);
        if (basic.pending) {
            result.notice = true;
            result.request = BasicTrainingRequest::Queued;
            result.requested = basic.pendingPolicy.exercise;
            return result;
        }
        if (m_notice && std::isfinite(acceptedSeconds) &&
            acceptedSeconds <= m_noticeUntilSeconds) {
            result.notice = true;
            result.requested = m_target;
            result.request = m_request == BasicTrainingRequest::Queued &&
                basic.policy.exercise == m_target
                ? BasicTrainingRequest::Committed : m_request;
        }
        return result;
    }

private:
    void clearButtonState() noexcept {
        m_primed = false;
        m_buttonWasDown = false;
        m_holding = false;
        m_holdSeconds = 0.0;
        m_fired = false;
    }

    bool m_primed = false;
    bool m_buttonWasDown = false;
    bool m_holding = false;
    bool m_fired = false;
    double m_lastAcceptedSeconds = 0.0;
    double m_holdSeconds = 0.0;
    bool m_notice = false;
    BasicTrainingRequest m_request = BasicTrainingRequest::None;
    BasicExercise m_target = BasicExercise::Deflection;
    double m_noticeUntilSeconds = 0.0;
};

} // namespace mdojo
