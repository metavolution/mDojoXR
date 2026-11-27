#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

#include "app/PresentationFeedback.h"
#include "render/DojoHudComposition.h"
#include "render/QuestHudComposition.h"
#include "render/SpatialCoachingIntent.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

class RecordingAudioEngine final : public mdojo::audio::AudioEngine {
public:
    bool start() override { return true; }
    void submit(const mdojo::audio::PlayRequest& request) override { requests.push_back(request); }
    void stop() noexcept override {}
    const char* backendName() const override { return "recording"; }

    std::vector<mdojo::audio::PlayRequest> requests;
};

bool checkMovementPromptCueEdgesAndRearms() {
    mdojo::PresentationFeedback feedback;
    const glm::vec3 listener(1.0f, 1.7f, -0.5f);

    if (feedback.observeMovementPrompt(mdojo::MovementPromptId::None, listener)) {
        return fail("no movement prompt emitted an audible cue");
    }
    const auto first = feedback.observeMovementPrompt(
        mdojo::MovementPromptId::ReachOverhead, listener);
    if (!first || first->id != mdojo::CueId::MovementPrompt ||
        first->position != listener) {
        return fail("new movement prompt did not emit a listener-centred cue");
    }
    if (feedback.observeMovementPrompt(mdojo::MovementPromptId::ReachOverhead, listener)) {
        return fail("continuous movement prompt emitted per-frame chatter");
    }
    if (feedback.observeMovementPrompt(mdojo::MovementPromptId::ReachLow, listener)) {
        // A direct prompt replacement is still one continuous coaching window:
        // retain the existing quiet-cue budget until analytics returns None.
        return fail("prompt replacement emitted a second cue before rearming");
    }
    (void)feedback.observeMovementPrompt(mdojo::MovementPromptId::None, listener);
    if (!feedback.observeMovementPrompt(mdojo::MovementPromptId::ReachLow, listener)) {
        return fail("movement prompt did not rearm after clearing");
    }
    return true;
}

bool checkOffHandPromptDeferredDuringTrackingLoss() {
    using namespace mdojo;
    for (const auto prompt : {MovementPromptId::OffHandPassive, MovementPromptId::HandAsymmetry}) {
        PresentationFeedback feedback;
        RecordingAudioEngine audio;
        TrackingFrame frame;
        frame.headsetTracked = frame.rightControllerTracked = 1;
        frame.leftControllerTracked = 0;
        SessionReadView session;
        session.movementPrompt = prompt;
        const std::array contacts{PresentationCue{CueId::BoltFire, {0.0f, 0.0f, 0.0f}}};
        session.presentationCues = contacts;

        auto projection = feedback.observe(session, frame);
        feedback.submitAudio(audio, session, projection);
        if (!projection.cues().empty() || audio.requests.size() != 1 ||
            audio.requests[0].id != CueId::BoltFire || session.movementPrompt != prompt)
            return fail("untracked off-hand prompt must defer its chime without hiding gameplay cues");
        session.presentationCues = {};
        if (!feedback.observe(session, frame).cues().empty())
            return fail("repeated untracked off-hand prompt emitted a hidden cue");

        frame.leftControllerTracked = 1;
        projection = feedback.observe(session, frame);
        if (projection.cues().size() != 1 || projection.cues()[0].id != CueId::MovementPrompt ||
            !feedback.observe(session, frame).cues().empty())
            return fail("restored tracking must acknowledge a pending off-hand prompt exactly once");
        frame.leftControllerTracked = 0;
        if (!feedback.observe(session, frame).cues().empty())
            return fail("tracking dropout must not emit an acknowledged prompt again");
        frame.leftControllerTracked = 1;
        if (!feedback.observe(session, frame).cues().empty())
            return fail("tracking return must not reannounce an already acknowledged prompt");

        frame.leftControllerTracked = 0;
        session.movementPrompt = MovementPromptId::None;
        (void)feedback.observe(session, frame);
        session.movementPrompt = prompt;
        if (!feedback.observe(session, frame).cues().empty())
            return fail("a new off-hand prompt during dropout must remain pending");
        session.movementPrompt = MovementPromptId::None;
        (void)feedback.observe(session, frame);
        frame.leftControllerTracked = 1;
        if (!feedback.observe(session, frame).cues().empty())
            return fail("a withdrawn off-hand prompt must not chime on tracking return");
        frame.leftControllerTracked = 0;
        session.movementPrompt = MovementPromptId::ReachOverhead;
        projection = feedback.observe(session, frame);
        if (projection.cues().size() != 1 || projection.cues()[0].id != CueId::MovementPrompt)
            return fail("missing left tracking must not suppress unrelated movement coaching");
    }
    return true;
}

bool checkHeadCacheUsesLastTrustedPose() {
    mdojo::PresentationFeedback feedback;
    mdojo::TrackingFrame tracked;
    tracked.headsetTracked = 1;
    tracked.headsetPose.position[0] = 2.0f;
    tracked.headsetPose.position[1] = 1.6f;
    tracked.headsetPose.position[2] = -1.0f;
    const glm::vec3 trusted = feedback.observeHead(tracked);

    mdojo::TrackingFrame lost;
    lost.headsetTracked = 0;
    if (feedback.observeHead(lost) != trusted) {
        return fail("presentation feedback replaced the trusted head pose during loss");
    }
    return true;
}

bool checkReachFocusCueRequiresCalibratedHintAndRearms() {
    mdojo::PresentationFeedback feedback;
    mdojo::ReachFocusHint hint;
    hint.valid = true;
    hint.head = {1.0f, 1.7f, -2.0f};
    hint.direction = {1.0f, 0.0f, 0.0f};
    hint.confidence = 0.59f;
    if (feedback.observeReachFocus(hint)) {
        return fail("uncalibrated reach focus emitted a chime");
    }
    hint.confidence = 0.60f;
    const auto first = feedback.observeReachFocus(hint);
    if (!first || first->id != mdojo::CueId::ReachFocus ||
        std::fabs(first->position.x - 1.72f) > 1.0e-5f ||
        std::fabs(first->position.y - 1.7f) > 1.0e-5f ||
        std::fabs(first->position.z + 2.0f) > 1.0e-5f) {
        return fail("calibrated reach focus did not emit at the beacon position");
    }
    if (feedback.observeReachFocus(hint)) {
        return fail("continuous reach focus emitted per-frame chatter");
    }
    hint.valid = false;
    (void)feedback.observeReachFocus(hint);
    hint.valid = true;
    if (!feedback.observeReachFocus(hint)) {
        return fail("withdrawn reach focus did not rearm its chime");
    }
    hint.head.x = std::numeric_limits<float>::quiet_NaN();
    if (feedback.observeReachFocus(hint)) {
        return fail("non-finite reach focus emitted a chime");
    }
    return true;
}

bool checkReachFocusFiniteBoundary() {
    using namespace mdojo;
    const float huge = std::numeric_limits<float>::max();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const ReachFocusHint valid{{1.0f, 0.0f, 0.0f}, {0.0f, 1.7f, 0.0f}, 0.8f, true};
    std::array<ReachFocusHint, 8> invalid;
    invalid.fill(valid);
    invalid[0].direction = {0.0f, 0.0f, 0.0f};
    invalid[1].direction = {1.0e-4f, 0.0f, 0.0f};
    invalid[2].direction = {huge, huge, 0.0f};
    invalid[3].direction.x = nan;
    invalid[4].direction.z = inf;
    invalid[5].head.y = -inf;
    invalid[6].confidence = nan;
    invalid[7].valid = false;

    for (const auto& hint : invalid) {
        PresentationFeedback feedback;
        if (feedback.observeReachFocus(hint)) return fail("invalid focus emitted a cue");
        const auto first = feedback.observeReachFocus(valid);
        if (!first || first->id != CueId::ReachFocus ||
            std::fabs(first->position.x - 0.72f) > 1.0e-5f ||
            feedback.observeReachFocus(valid)) {
            return fail("invalid focus consumed the next valid edge or repeated it");
        }
        if (feedback.observeReachFocus(hint) || !feedback.observeReachFocus(valid) ||
            feedback.observeReachFocus(valid)) {
            return fail("withdrawing an invalid focus did not rearm exactly once");
        }
    }

    PresentationFeedback feedback;
    RecordingAudioEngine audio;
    const std::array cues{PresentationCue{CueId::BoltFire, {huge, 0.0f, 0.0f}}};
    SessionReadView session;
    session.presentationCues = cues;
    PresentationFeedbackFrame projection;
    projection.listener = {-huge, 0.0f, 0.0f};
    projection.append(PresentationCue{CueId::MovementPrompt, {nan, 0.0f, 0.0f}});
    feedback.submitAudio(audio, session, projection);
    if (audio.requests.size() != 2 || audio.requests[0].id != CueId::BoltFire ||
        audio.requests[1].id != CueId::MovementPrompt) {
        return fail("invalid completed or derived cue lost its audio identity or order");
    }
    for (const auto& request : audio.requests) {
        if (!std::isfinite(request.pan) || !std::isfinite(request.gain) ||
            request.pan != 0.0f || request.gain != 0.0f) {
            return fail("invalid completed or derived cue reached the sink non-silent");
        }
    }
    return true;
}

bool checkGuidedReachCalibrationAudioIsEdgeTriggered() {
    mdojo::PresentationFeedback feedback;
    const glm::vec3 listener(0.0f, 1.7f, 0.0f);
    mdojo::GuidedReachCalibrationState calibration;

    calibration.phase = mdojo::GuidedReachCalibrationPhase::Armed;
    if (feedback.observeGuidedReachCalibration(calibration, listener)) {
        return fail("armed reach calibration emitted unsolicited audio");
    }

    calibration.phase = mdojo::GuidedReachCalibrationPhase::Sampling;
    const auto sampling = feedback.observeGuidedReachCalibration(calibration, listener);
    if (!sampling || sampling->id != mdojo::CueId::ReachCalibrationSampling ||
        sampling->position != listener) {
        return fail("sampling edge did not emit one listener-centred calibration cue");
    }
    if (feedback.observeGuidedReachCalibration(calibration, listener)) {
        return fail("continuous calibration sampling emitted per-frame chatter");
    }

    calibration.phase = mdojo::GuidedReachCalibrationPhase::Committed;
    calibration.lastOutcome = mdojo::GuidedReachCalibrationOutcome::Committed;
    calibration.outcomeRevision = 1;
    const auto committed = feedback.observeGuidedReachCalibration(calibration, listener);
    if (!committed || committed->id != mdojo::CueId::ReachCalibrationCommitted) {
        return fail("calibration commit did not emit its terminal acknowledgement");
    }
    if (feedback.observeGuidedReachCalibration(calibration, listener)) {
        return fail("persistent committed state repeated terminal audio");
    }

    calibration.phase = mdojo::GuidedReachCalibrationPhase::Sampling;
    if (!feedback.observeGuidedReachCalibration(calibration, listener)) {
        return fail("new calibration attempt did not re-emit sampling onset");
    }
    calibration.phase = mdojo::GuidedReachCalibrationPhase::Rejected;
    calibration.lastOutcome = mdojo::GuidedReachCalibrationOutcome::Rejected;
    calibration.outcomeRevision = 2;
    const auto rejected = feedback.observeGuidedReachCalibration(calibration, listener);
    if (!rejected || rejected->id != mdojo::CueId::ReachCalibrationRejected) {
        return fail("calibration rejection did not emit one retry acknowledgement");
    }
    return true;
}

bool checkCompletedStepAudioDispatchIsOrderedAndBounded() {
    mdojo::PresentationFeedback feedback;
    RecordingAudioEngine audio;
    mdojo::TrackingFrame frame;
    frame.headsetTracked = 1;
    frame.headsetPose.position[0] = 0.5f;
    frame.headsetPose.position[1] = 1.7f;
    frame.headsetPose.position[2] = -0.25f;

    const std::array<mdojo::PresentationCue, 1> cues = {{
        {mdojo::CueId::BoltFire, {1.5f, 1.7f, -0.25f}},
    }};
    mdojo::SessionReadView session;
    session.presentationCues = cues;
    session.movementPrompt = mdojo::MovementPromptId::ReachOverhead;
    session.reachFocus = {{1.0f, 0.0f, 0.0f}, {0.5f, 1.7f, -0.25f}, 0.60f, true};
    const glm::vec3& listener = feedback.submitAudio(
        audio, session, frame, mdojo::GuidedReachCalibrationState{});
    if (listener != glm::vec3(0.5f, 1.7f, -0.25f) || audio.requests.size() != 3 ||
        audio.requests[0].id != mdojo::CueId::BoltFire ||
        audio.requests[1].id != mdojo::CueId::MovementPrompt ||
        audio.requests[1].pan != 0.0f || audio.requests[1].gain != 1.0f ||
        audio.requests[2].id != mdojo::CueId::ReachFocus ||
        audio.requests[2].pan < 0.99f || audio.requests[2].gain >= 1.0f) {
        return fail("completed-step audio dispatch lost coaching order or reach direction");
    }

    session.presentationCues = {};
    (void)feedback.submitAudio(audio, session, frame);
    if (audio.requests.size() != 3) {
        return fail("continuous coaching state produced a second cue");
    }
    session.movementPrompt = mdojo::MovementPromptId::None;
    (void)feedback.submitAudio(audio, session, frame);
    session.movementPrompt = mdojo::MovementPromptId::ReachLow;
    (void)feedback.submitAudio(audio, session, frame);
    if (audio.requests.size() != 4 ||
        audio.requests.back().id != mdojo::CueId::MovementPrompt) {
        return fail("cleared movement prompt did not rearm completed-step audio feedback");
    }
    return true;
}

bool checkSharedCoachingAdmissionAndResume() {
    using namespace mdojo;
    SessionReadView active;
    active.movementPrompt = MovementPromptId::ReachOverhead;
    std::snprintf(active.hud.movementPrompt, sizeof(active.hud.movementPrompt), "%s",
                  movementPromptText(active.movementPrompt));
    active.hud.health = active.hud.maxHealth = 100.0f;
    active.hud.energy = active.hud.maxEnergy = 100.0f;
    active.reachFocus = {{1.0f, 0.0f, 0.0f}, {0.0f, 1.7f, 0.0f}, 0.8f, true};
    TrackingFrame frame;
    frame.headsetTracked = frame.rightControllerTracked = frame.leftControllerTracked = 1;
    frame.headsetPose.position[1] = 1.7f;
    const std::array contacts{PresentationCue{CueId::WellnessHoldComplete, {0, 1.7f, 0}}};

    std::array<SessionReadView, 6> quiet;
    quiet.fill(active);
    quiet[0].runComplete = true;
    quiet[1].basicPlayer.available = quiet[1].basicPlayer.recovering = true;
    quiet[2].basicPlayer.available = quiet[2].basicPlayer.interactionPaused = true;
    quiet[3].flowProgress.available = quiet[3].flowProgress.holding = true;
    quiet[3].flowProgress.holdGuidance = FlowHoldGuidance::Holding;
    quiet[4].flowProgress.available = quiet[4].flowProgress.waitingForOffHand = true;
    quiet[5].flowProgress.available = quiet[5].flowProgress.complete = true;

    for (auto& session : quiet) {
        PresentationFeedback feedback;
        RecordingAudioEngine audio;
        session.presentationCues = contacts;
        const auto rawPrompt = session.movementPrompt;
        const auto rawFocus = session.reachFocus;
        const auto quietModel = session;
        const auto hud = movementCoachingHudModel(session);
        if (movementCoachingAllowed(session) || movementCoachingPrompt(session) != MovementPromptId::None ||
            hud.movementPrompt[0] != '\0' || composeSpatialCoachingIntent(session).active()) {
            return fail("quiet/terminal exercise leaked movement coaching into a presentation channel");
        }
        // Actual completed gameplay cues and explicit calibration retain their
        // own authority. Withdrawing analytics coaching cannot silence them.
        GuidedReachCalibrationState calibration;
        calibration.phase = GuidedReachCalibrationPhase::Sampling;
        auto projection = feedback.observe(session, frame, calibration);
        feedback.submitAudio(audio, session, projection);
        if (audio.requests.size() != 2 || audio.requests[0].id != CueId::WellnessHoldComplete ||
            audio.requests[1].id != CueId::ReachCalibrationSampling) {
            return fail("quiet coaching policy silenced real gameplay/calibration or emitted a movement cue");
        }
        const auto quest = composeQuestHud(session, frame, false);
        for (std::size_t i = 0; i < quest.lineCount; ++i) {
            if (std::strstr(quest.lines[i].text.data(), movementPromptText(rawPrompt)) ||
                std::strstr(quest.lines[i].text.data(), "SWING RIGHT SABER"))
                return fail("Quest quiet state retained a generic swing instruction");
        }
        const auto warning = composeQuestHud(session, frame, true);
        if (warning.lineCount == 0 ||
            warning.lines[warning.lineCount - 1].tone != QuestHudTone::RecordingWarning)
            return fail("coaching admission hid a recording warning");
        const auto desktop = composeDojoHud({
            .model = hud, .tracking = frame, .framebufferExtent = {1280, 720},
            .movementPrompt = movementCoachingPrompt(session),
            .detail = DojoHudDetail::CompactPreview, .flowProgress = &session.flowProgress,
        });
        for (std::size_t i = 0; i < desktop.layout.count; ++i)
            if (std::strstr(desktop.layout.lines[i].text, movementPromptText(rawPrompt)))
                return fail("desktop quiet state retained a generic movement instruction");
        if (session.movementPrompt != rawPrompt || session.reachFocus.valid != rawFocus.valid ||
            session.reachFocus.confidence != rawFocus.confidence ||
            session.reachFocus.direction != rawFocus.direction ||
            session.hud.movementPrompt[0] == '\0' || hud.score != session.hud.score ||
            hud.health != session.hud.health) {
            return fail("presentation policy modified raw analytics or unrelated HUD facts");
        }

        // Suppressed intervals do not spend a hidden audible edge. Resuming
        // real movement work announces each re-admitted cue exactly once.
        audio.requests.clear();
        session = active;
        for (int i = 0; i < 3; ++i) {
            projection = feedback.observe(session, frame);
            feedback.submitAudio(audio, session, projection);
        }
        if (audio.requests.size() != 2 || audio.requests[0].id != CueId::MovementPrompt ||
            audio.requests[1].id != CueId::ReachFocus ||
            composeSpatialCoachingIntent(session).cue != SpatialCoachingCue::TargetReach ||
            movementCoachingHudModel(session).movementPrompt[0] == '\0') {
            return fail("resumed movement coaching lost its single edge or host agreement");
        }
        session = quietModel;
        session.presentationCues = {};
        for (int i = 0; i < 3; ++i) {
            projection = feedback.observe(session, frame);
            feedback.submitAudio(audio, session, projection);
        }
        if (audio.requests.size() != 2)
            return fail("withdrawing active coaching emitted a hidden or repeated cue");
        session = active;
        for (int i = 0; i < 3; ++i) {
            projection = feedback.observe(session, frame);
            feedback.submitAudio(audio, session, projection);
        }
        if (audio.requests.size() != 4 || audio.requests[2].id != CueId::MovementPrompt ||
            audio.requests[3].id != CueId::ReachFocus)
            return fail("a second actionable coaching episode did not rearm exactly once");
    }
    return true;
}

}  // namespace

int main() {
    if (!checkMovementPromptCueEdgesAndRearms() || !checkOffHandPromptDeferredDuringTrackingLoss() ||
        !checkHeadCacheUsesLastTrustedPose() ||
        !checkReachFocusCueRequiresCalibratedHintAndRearms() ||
        !checkReachFocusFiniteBoundary() ||
        !checkGuidedReachCalibrationAudioIsEdgeTriggered() ||
        !checkCompletedStepAudioDispatchIsOrderedAndBounded() ||
        !checkSharedCoachingAdmissionAndResume()) {
        return 1;
    }
    std::printf("presentation feedback contract ok\n");
    return 0;
}
