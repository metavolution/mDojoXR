#pragma once

// PresentationFeedback — app-owned derivation of transient presentation facts
// from one already-completed session step.
//
// The key boundary is two-stage:
//   completed session/tracking/calibration read state
//     -> PresentationFeedbackFrame (bounded value; no sink authority)
//     -> sink-specific projection such as spatial audio
//
// This prevents audio from becoming the accidental owner of movement/reach/
// calibration acknowledgement edges. The derived cues remain presentation-only:
// they never feed gameplay, tracking, persistence, or termination.

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "app/PresentationHeadPose.h"
#include "app/TrackingResumeFeedback.h"
#include "audio/AudioEngine.h"
#include "gameplay/PresentationCue.h"
#include "movement/MovementCoverage.h"
#include "render/MovementCoachingPolicy.h"
#include "session/SessionReadView.h"
#include "tracking/GuidedReachCalibration.h"

namespace mdojo {

struct PresentationFeedbackFrame {
    static constexpr std::size_t kMaxDerivedCues = 4;

    glm::vec3 listener{0.0f};
    glm::quat listenerRotation{1.0f, 0.0f, 0.0f, 0.0f};
    std::array<PresentationCue, kMaxDerivedCues> derivedCues{};
    std::size_t derivedCueCount = 0;
    TrackingResumeView trackingResume{};

    void append(const std::optional<PresentationCue>& cue) noexcept {
        if (!cue || derivedCueCount >= derivedCues.size()) return;
        derivedCues[derivedCueCount++] = *cue;
    }

    [[nodiscard]] std::span<const PresentationCue> cues() const noexcept {
        return std::span<const PresentationCue>(derivedCues).first(derivedCueCount);
    }
};

class PresentationFeedback {
public:
    // Derive one bounded presentation value from already-completed truth. The
    // trusted head cache is shared by camera/listener projection, while edge
    // detectors produce at most one cue each for movement prompt, reach focus,
    // guided reach calibration, and a stable Basic tracking return.
    [[nodiscard]] PresentationFeedbackFrame observe(
        const SessionReadView& session,
        const TrackingFrame& frame,
        const GuidedReachCalibrationState& calibration = GuidedReachCalibrationState{},
        float continuousSampleDeltaSeconds = 0.0f,
        float rulesDeltaSeconds = 0.0f) {
        PresentationFeedbackFrame projection;
        projection.listener = observeHead(frame);
        projection.listenerRotation = m_headPose.rotation();
        const bool coachingAllowed = movementCoachingAllowed(session);
        const MovementPromptId prompt = coachingAllowed ? session.movementPrompt
                                                        : MovementPromptId::None;
        // Off-hand prompts cannot be acted on without a tracked left hand.
        // Defer their audible acknowledgement without clearing the latch: a
        // prompt first observed during dropout can chime when tracking returns,
        // while one already acknowledged does not chime again after a dropout.
        const bool awaitingOffHand = frame.leftControllerTracked == 0 &&
            (prompt == MovementPromptId::OffHandPassive ||
             prompt == MovementPromptId::HandAsymmetry);
        if (!awaitingOffHand)
            projection.append(observeMovementPrompt(prompt, projection.listener));
        // Suppressed coaching withdraws its presentation edge. If it becomes
        // actionable again, one new cue may acknowledge that visible episode;
        // hidden prompts never consume the audible edge or chatter per frame.
        projection.append(observeReachFocus(coachingAllowed ? session.reachFocus : ReachFocusHint{}));
        projection.append(observeGuidedReachCalibration(calibration,
                                                        projection.listener));
        projection.trackingResume = m_trackingResume.observe(
            session, frame, continuousSampleDeltaSeconds, rulesDeltaSeconds);
        if (projection.trackingResume.justResumed)
            projection.append(PresentationCue{CueId::TrackingResumed, projection.listener});
        return projection;
    }

    // Audio consumes the already-derived frame. It cannot create or re-arm
    // presentation edges; sink availability therefore cannot change which
    // transient presentation facts existed for the completed step.
    void submitAudio(audio::AudioEngine& sink,
                     const SessionReadView& session,
                     const PresentationFeedbackFrame& projection) const {
        session.forEachPresentationCue([&](const PresentationCue& cue) {
            sink.submit(audio::spatializeCue(
                cue, projection.listener, projection.listenerRotation));
        });
        for (const PresentationCue& cue : projection.cues()) {
            sink.submit(audio::spatializeCue(
                cue, projection.listener, projection.listenerRotation));
        }
    }

    // Compatibility convenience for focused callers/contracts. Active runtime
    // code uses observe() + submitAudio() explicitly so derived event ownership
    // is visible at the session-presentation transaction boundary.
    glm::vec3 submitAudio(
        audio::AudioEngine& sink,
        const SessionReadView& session,
        const TrackingFrame& frame,
        const GuidedReachCalibrationState& calibration = GuidedReachCalibrationState{}) {
        const PresentationFeedbackFrame projection = observe(session, frame, calibration);
        submitAudio(sink, session, projection);
        return projection.listener;
    }

    // The camera and spatial-audio listener share one trusted head cache, so a
    // brief invalid raw head pose cannot split the visual and audible frame.
    const glm::vec3& observeHead(const TrackingFrame& frame) {
        return m_headPose.observe(frame);
    }

    // Reset spatial reference only; prompt/calibration acknowledgement latches
    // retain their own semantics and do not replay cues after origin recovery.
    void resetHeadPose() noexcept { m_headPose.reset(); }

    // A source/acquisition boundary starts a new observation history. It must
    // not turn a previous origin's pending dropout into a recovered-play cue.
    void resetTrackingResume() noexcept { m_trackingResume.reset(); }

    // Emit exactly once when analytics activates a coaching prompt. The prompt
    // itself remains analytics truth; this optional cue is merely a transient
    // acknowledgement and re-arms only after the prompt has cleared.
    std::optional<PresentationCue> observeMovementPrompt(
        MovementPromptId prompt, const glm::vec3& listener) noexcept {
        if (prompt == MovementPromptId::None) {
            m_movementPromptCueActive = false;
            return std::nullopt;
        }
        if (m_movementPromptCueActive) return std::nullopt;
        m_movementPromptCueActive = true;
        return PresentationCue{CueId::MovementPrompt, listener};
    }

    // A calibrated focus hint already drives the quiet world-space beacon in
    // the renderer. A single chime at that same position makes the transition
    // from "collecting evidence" to "one useful next reach" readable without
    // turning a continuously changing analytics value into feedback chatter.
    // It re-arms only when the analytics owner withdraws the hint.
    std::optional<PresentationCue> observeReachFocus(const ReachFocusHint& hint) noexcept {
        constexpr float kMinChimeConfidence = 0.60f;
        if (!hint.valid || !std::isfinite(hint.confidence) ||
            hint.confidence < kMinChimeConfidence ||
            !std::isfinite(hint.head.x) || !std::isfinite(hint.head.y) ||
            !std::isfinite(hint.head.z) || !std::isfinite(hint.direction.x) ||
            !std::isfinite(hint.direction.y) || !std::isfinite(hint.direction.z)) {
            m_reachFocusCueActive = false;
            return std::nullopt;
        }
        // Match the world beacon's directional admission. Finite components
        // can still overflow when squared or when projected into world space.
        // Do not latch an inaudible/invalid acknowledgement: a later valid
        // hint should still get its single chime.
        const float directionLength2 = glm::dot(hint.direction, hint.direction);
        const glm::vec3 position = hint.head + hint.direction * 0.72f;
        if (!std::isfinite(directionLength2) || directionLength2 <= 1.0e-6f ||
            !std::isfinite(position.x) || !std::isfinite(position.y) ||
            !std::isfinite(position.z)) {
            m_reachFocusCueActive = false;
            return std::nullopt;
        }
        if (m_reachFocusCueActive) return std::nullopt;
        m_reachFocusCueActive = true;
        return PresentationCue{CueId::ReachFocus, position};
    }

    // Calibration owns the protocol and exposes only a value read model.
    // Presentation acknowledges *edges*: one quiet onset when sampling starts,
    // and one terminal acknowledgement per outcome revision. A persistent HUD
    // state therefore never becomes per-frame feedback chatter.
    std::optional<PresentationCue> observeGuidedReachCalibration(
        const GuidedReachCalibrationState& calibration,
        const glm::vec3& listener) noexcept {
        const bool newOutcome = calibration.outcomeRevision != 0 &&
                                calibration.outcomeRevision != m_calibrationOutcomeRevision;
        if (newOutcome) {
            m_calibrationOutcomeRevision = calibration.outcomeRevision;
            m_calibrationPhase = calibration.phase;
            switch (calibration.lastOutcome) {
                case GuidedReachCalibrationOutcome::Committed:
                    return PresentationCue{CueId::ReachCalibrationCommitted, listener};
                case GuidedReachCalibrationOutcome::Rejected:
                    return PresentationCue{CueId::ReachCalibrationRejected, listener};
                case GuidedReachCalibrationOutcome::None:
                    break;
            }
        }

        const bool enteredSampling =
            calibration.phase == GuidedReachCalibrationPhase::Sampling &&
            m_calibrationPhase != GuidedReachCalibrationPhase::Sampling;
        m_calibrationPhase = calibration.phase;
        if (enteredSampling) {
            return PresentationCue{CueId::ReachCalibrationSampling, listener};
        }
        return std::nullopt;
    }

private:
    PresentationHeadPose m_headPose;
    TrackingResumeFeedback m_trackingResume;
    bool m_movementPromptCueActive = false;
    bool m_reachFocusCueActive = false;
    GuidedReachCalibrationPhase m_calibrationPhase = GuidedReachCalibrationPhase::Disabled;
    uint32_t m_calibrationOutcomeRevision = 0;
};

}  // namespace mdojo
