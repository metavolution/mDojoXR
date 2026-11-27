#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

#include "app/QuestHapticFeedback.h"
#include "app/SessionPresentationState.h"
#include "render/QuestHudComposition.h"

namespace {
using namespace mdojo;
bool ok = true;
void expect(bool value, const char* message) {
    if (!value) {
        ok = false;
        std::fprintf(stderr, "FAIL: %s\n", message);
    }
}

SessionReadView readySession() {
    SessionReadView session;
    session.basicPlayer.available = true;
    session.basicDrill.available = true;
    session.saberValid = true;
    session.hud.energy = session.hud.maxEnergy = 100.0f;
    return session;
}

TrackingFrame readyFrame() {
    TrackingFrame frame;
    frame.headsetTracked = frame.rightControllerTracked = 1;
    frame.headsetPose.position[0] = 3.0f;
    frame.headsetPose.position[1] = 1.7f;
    return frame;
}

TrackingResumeView tick(TrackingResumeFeedback& feedback,
                        const SessionReadView& session, const TrackingFrame& frame,
                        float continuous = 0.1f, float rules = 0.1f) {
    return feedback.observe(session, frame, continuous, rules);
}

void lose(TrackingResumeFeedback& feedback, const SessionReadView& session,
          TrackingFrame frame, bool head = false) {
    if (head) frame.headsetTracked = 0;
    else frame.rightControllerTracked = 0;
    const auto view = tick(feedback, session, frame);
    expect(!view.visible && !view.justResumed, "loss must withdraw all resume feedback");
}

TrackingResumeView returnToReady(TrackingResumeFeedback& feedback,
                                const SessionReadView& session,
                                const TrackingFrame& frame) {
    expect(!tick(feedback, session, frame).visible,
           "first ready sample must not credit the interval crossing loss");
    expect(!tick(feedback, session, frame).visible, "one ready interval is too short");
    expect(!tick(feedback, session, frame).visible, "two ready intervals are too short");
    return tick(feedback, session, frame);
}

void checkReturnEdgesAndLifetime() {
    TrackingResumeFeedback feedback;
    const auto session = readySession();
    const auto frame = readyFrame();
    lose(feedback, session, frame);
    for (int i = 0; i < 8; ++i)
        expect(!tick(feedback, session, frame).visible, "startup must not invent a return");

    lose(feedback, session, frame);
    auto view = returnToReady(feedback, session, frame);
    expect(view.visible && view.justResumed, "stable return must announce exactly one edge");
    view = tick(feedback, session, frame);
    expect(view.visible && !view.justResumed, "notice must outlive its single audio edge");
    for (int i = 0; i < 20; ++i) {
        view = tick(feedback, session, frame);
        expect(!view.justResumed, "stable tracking must not chatter");
    }
    expect(!view.visible, "notice must expire within two seconds of ready rules time");
    lose(feedback, session, frame, true);
    view = returnToReady(feedback, session, frame);
    expect(view.justResumed, "real head loss must rearm the same acknowledgement");
    lose(feedback, session, frame);
    expect(returnToReady(feedback, session, frame).justResumed,
           "new loss during notice must clear it and permit a later return");
}

void checkFlickerGapsAndInvalidTime() {
    const auto session = readySession();
    const auto frame = readyFrame();
    for (float dt : {0.0f, -0.1f, 0.2f,
                     std::numeric_limits<float>::quiet_NaN(),
                     std::numeric_limits<float>::infinity()}) {
        TrackingResumeFeedback feedback;
        (void)tick(feedback, session, frame);
        lose(feedback, session, frame);
        (void)tick(feedback, session, frame);
        (void)tick(feedback, session, frame);
        expect(!tick(feedback, session, frame, dt).visible,
               "missing or invalid interval must reset stability");
        expect(!tick(feedback, session, frame).visible, "gap cannot carry prior stability");
        expect(!tick(feedback, session, frame).visible, "gap cannot credit missing time");
        expect(tick(feedback, session, frame).justResumed,
               "new continuous intervals must recover after a gap");
        expect(!tick(feedback, session, frame, dt).visible,
               "unobserved continuity must withdraw an existing ready notice");
        expect(!tick(feedback, session, frame).justResumed,
               "gap without critical tracking loss must not replay audio");
    }
    TrackingResumeFeedback feedback;
    (void)tick(feedback, session, frame);
    for (int i = 0; i < 8; ++i) {
        lose(feedback, session, frame);
        (void)tick(feedback, session, frame);
        expect(!tick(feedback, session, frame).visible,
               "tracking flicker must not aggregate disjoint readiness windows");
    }
    expect(!tick(feedback, session, frame, 0.1f, 1000.0f).visible,
           "rules time must never replace observed stability time");
    expect(tick(feedback, session, frame).justResumed, "flicker must permit a stable return");
    expect(tick(feedback, session, frame, 0.1f, 1000.0f).visible,
           "extreme rules delta must be bounded for notice aging");

    for (float dt : {1.0f / 72.0f, 1.0f / 90.0f}) {
        TrackingResumeFeedback paced;
        (void)tick(paced, session, frame, dt, dt);
        lose(paced, session, frame);
        (void)tick(paced, session, frame, dt, dt);
        double elapsed = 0.0;
        int edges = 0;
        for (int i = 0; i < 100; ++i) {
            elapsed += dt;
            const auto view = tick(paced, session, frame, dt, dt);
            expect(!view.justResumed || elapsed >= 0.3,
                   "XR pacing must not announce before enough continuous observation");
            edges += view.justResumed;
        }
        expect(edges == 1, "72/90 Hz observation must produce exactly one return");
    }
}

void checkDomainAndSourceBoundaries() {
    auto session = readySession();
    auto frame = readyFrame();
    TrackingResumeFeedback feedback;
    (void)tick(feedback, session, frame);
    session.basicPlayer.recovering = true;
    expect(!tick(feedback, session, frame).visible, "health recovery cannot claim readiness");
    session.basicPlayer.recovering = false;
    for (int i = 0; i < 8; ++i)
        expect(!tick(feedback, session, frame).visible, "health recovery alone is not tracking loss");
    lose(feedback, session, frame);
    session.saberValid = false;
    for (int i = 0; i < 8; ++i)
        expect(!tick(feedback, session, frame).visible, "unavailable saber cannot confirm readiness");
    session.saberValid = true;
    session.basicPlayer.interactionPaused = true;
    expect(!tick(feedback, session, frame).visible, "paused interaction cannot confirm readiness");
    session.basicPlayer.interactionPaused = false;
    expect(returnToReady(feedback, session, frame).justResumed,
           "domain readiness after genuine tracking loss must permit confirmation");

    for (uint8_t source : {uint8_t(1), uint8_t(2), uint8_t(3), uint8_t(255)}) {
        lose(feedback, session, frame);
        frame.sourceKind = source;
        for (int i = 0; i < 8; ++i)
            expect(!tick(feedback, session, frame).visible, "synthetic/unknown sources stay quiet");
        frame.sourceKind = 0;
        for (int i = 0; i < 8; ++i)
            expect(!tick(feedback, session, frame).visible, "source changes must discard old pending loss");
    }
    lose(feedback, session, frame);
    feedback.reset();
    for (int i = 0; i < 8; ++i)
        expect(!tick(feedback, session, frame).visible, "same-source acquisition reset must discard pending loss");
    session.runComplete = true;
    expect(!tick(feedback, session, frame).visible, "completed run must withdraw feedback");
    session.runComplete = false;
    session.basicPlayer.available = false;
    lose(feedback, session, frame);
    session.basicPlayer.available = true;
    for (int i = 0; i < 8; ++i)
        expect(!tick(feedback, session, frame).visible, "unavailable Basic must not arm return");
}

class RecordingAudio final : public audio::AudioEngine {
public:
    bool start() override { return true; }
    void submit(const audio::PlayRequest& request) override { requests.push_back(request); }
    void stop() noexcept override {}
    const char* backendName() const override { return "recording"; }
    std::vector<audio::PlayRequest> requests;
};

void checkActiveTransactionAndCueBudget() {
    SessionPresentationState presentation;
    SessionExecution::CompletedStep step{};
    step.session.view = readySession();
    step.capture.frame = readyFrame();
    step.session.rulesDeltaSeconds = 0.1f;
    step.session.continuousSampleDeltaSeconds = 0.1f;
    RecordingAudio audio;
    (void)presentation.observe(step, audio);
    step.capture.frame.rightControllerTracked = 0;
    (void)presentation.observe(step, audio);
    step.capture.frame.rightControllerTracked = 1;
    for (int i = 0; i < 3; ++i)
        expect(!presentation.observe(step, audio).feedback.trackingResume.visible,
               "active transaction must use the continuous clock rather than immediate reacquisition");
    auto projection = presentation.observe(step, audio);
    expect(projection.feedback.trackingResume.justResumed && audio.requests.size() == 1,
           "both hosts' shared transaction must dispatch exactly one tracking return cue");
    if (!audio.requests.empty()) {
        const auto& request = audio.requests.back();
        const auto voice = audio::voiceForRequest(request);
        expect(request.id == CueId::TrackingResumed && request.pan == 0.0f && request.gain == 1.0f,
               "return cue must be listener-centered rather than a direction or physical contact");
        expect(voice.wave == audio::Wave::Sine && voice.gain <= 0.16f &&
               voice.duration <= 0.24f && voice.attack > 0.0f && voice.release > 0.0f,
               "confirmation must use a quiet short note with smooth onset/release");
    }
    expect(!questHapticPulseForCue(CueId::TrackingResumed), "tracking return must not imply contact haptics");
    const std::array cue{PresentationCue{CueId::TrackingResumed, {}}};
    auto read = readySession();
    read.presentationCues = cue;
    GameplayImpactFx impacts;
    impacts.observe(read);
    expect(impacts.samples().empty(), "return acknowledgement must not produce a gameplay impact");

    step.capture.frame.headsetTracked = 0;
    (void)presentation.observe(step, audio);
    step.capture.frame.headsetTracked = 1;
    step.transition.resetPresentationHistory = true;
    (void)presentation.observe(step, audio);
    step.transition.resetPresentationHistory = false;
    for (int i = 0; i < 8; ++i)
        expect(!presentation.observe(step, audio).feedback.trackingResume.visible,
               "shared source/acquisition transition must discard pending return");
    expect(audio.requests.size() == 1, "source reset must not replay the old return audio");

    // Simultaneous derived edges must not evict calibration/reach/movement cues.
    PresentationFeedback feedback;
    auto frame = readyFrame();
    auto session = readySession();
    (void)feedback.observe(session, frame, {}, 0.1f, 0.1f);
    frame.rightControllerTracked = 0;
    (void)feedback.observe(session, frame, {}, 0.1f, 0.1f);
    frame.rightControllerTracked = 1;
    for (int i = 0; i < 3; ++i) (void)feedback.observe(session, frame, {}, 0.1f, 0.1f);
    session.movementPrompt = MovementPromptId::ReachOverhead;
    session.reachFocus.valid = true;
    session.reachFocus.confidence = 0.8f;
    session.reachFocus.direction = {1, 0, 0};
    GuidedReachCalibrationState calibration;
    calibration.phase = GuidedReachCalibrationPhase::Sampling;
    const auto simultaneous = feedback.observe(session, frame, calibration, 0.1f, 0.1f);
    expect(simultaneous.derivedCueCount == 4 && simultaneous.cues().back().id == CueId::TrackingResumed,
           "four simultaneous derived edges must fit the fixed cue budget without dropping a cue");
}

// Both platform hosts consume this same completed-step projection. A source
// change or sample gap must discard old-world visual history, but the current
// completed step's cue and saber are still eligible for presentation.
void checkPresentationHistoryContinuity() {
    for (bool sourceTransition : {false, true}) {
        SessionPresentationState presentation;
        SessionExecution::CompletedStep step{};
        RecordingAudio audio;
        step.capture.frame = readyFrame();
        step.session.view = readySession();
        step.session.rulesDeltaSeconds = 0.04f;
        step.session.continuousSampleDeltaSeconds = 0.04f;
        std::array cues{PresentationCue{CueId::PracticeTargetHit, {1, 0, 0}}};
        step.session.view.presentationCues = cues;
        step.session.view.saber = {{0, 1, 0}, {0, 1, -1}};
        (void)presentation.observe(step, audio);
        step.session.view.presentationCues = {};
        step.session.view.saber = {{0.1f, 1, 0}, {0.1f, 1, -1}};
        (void)presentation.observe(step, audio);
        expect(presentation.saberTrail().samples().size() == 2 &&
                   presentation.impactFx().samples().size() == 1,
               "ordinary completed steps must retain both presentation histories");

        cues[0] = PresentationCue{CueId::BoltDeflect, {9, 0, 0}};
        step.session.view.presentationCues = cues;
        step.session.view.saber = {{2, 1, 0}, {2, 1, -1}};
        step.transition.resetPresentationHistory = sourceTransition;
        step.session.kinematicContinuityBroken = !sourceTransition;
        (void)presentation.observe(step, audio);
        const auto trail = presentation.saberTrail().samples();
        const auto impacts = presentation.impactFx().samples();
        expect(trail.size() == 1 && trail[0].segment.base.x == 2.0f &&
                   trail[0].motionMetersPerSecond == 0.0f,
               "continuity boundary must seed the new saber without cross-boundary motion");
        expect(impacts.size() == 1 && impacts[0].kind == GameplayImpactFxKind::BoltDeflect &&
                   impacts[0].position.x == 9.0f,
               "continuity boundary must clear old impacts and preserve the current cue");
        expect(step.session.view.presentationCues.size() == 1 &&
                   step.session.view.presentationCues[0].id == CueId::BoltDeflect &&
                   step.session.view.saber.base.x == 2.0f,
               "presentation reset must not mutate the completed session view");
        step.transition.resetPresentationHistory = false;
        step.session.kinematicContinuityBroken = false;
        step.session.view.presentationCues = {};
        step.session.view.saber = {{2.1f, 1, 0}, {2.1f, 1, -1}};
        (void)presentation.observe(step, audio);
        expect(presentation.saberTrail().samples().size() == 2 &&
                   presentation.saberTrail().samples().front().motionMetersPerSecond > 0.0f &&
                   presentation.impactFx().samples().size() == 1,
               "new continuity segment must resume ordinary history accumulation");
    }
}

void checkQuestHudPriority() {
    auto session = readySession();
    auto frame = readyFrame();
    const TrackingResumeView resume{.visible = true};
    auto hud = composeQuestHud(session, frame, false, {}, {}, resume);
    expect(hud.lineCount == 3 &&
           std::strcmp(hud.lines[2].text.data(), "TRACKING READY - RESUME GENTLY") == 0,
           "Quest must display the shared notice inside the existing three-line budget");
    const auto tone = [&] { return composeQuestHud(session, frame, false, {}, {}, resume).lines[2].tone; };
    frame.headsetTracked = 0;
    expect(tone() == QuestHudTone::TrackingWarning, "head loss must outrank stale ready notice");
    hud = composeQuestHud(session, frame, false, {}, {}, resume);
    expect(std::strstr(hud.lines[2].text.data(), "HEAD TRACKING LOST"), "Quest must explain head loss");
    expect(composeQuestHud(session, frame, true, {}, {}, resume).lines[2].tone == QuestHudTone::RecordingWarning,
           "recording failure must retain first priority");
    frame.headsetTracked = 1;
    frame.rightControllerTracked = 0;
    expect(tone() == QuestHudTone::TrackingWarning, "controller loss must outrank ready notice");
    frame.rightControllerTracked = 1;
    session.basicPlayer.recovering = true;
    expect(tone() == QuestHudTone::Recovery, "health recovery must outrank ready notice");
    session.basicPlayer.recovering = false;
    session.combat.available = true;
    session.combat.incomingBolts = 1;
    expect(tone() == QuestHudTone::Threat, "incoming bolts must outrank ready notice");
    session.combat.incomingBolts = 0;
    session.combat.chargingMarksmen = 1;
    expect(tone() == QuestHudTone::Charge, "charge warnings must outrank ready notice");
    session.combat.chargingMarksmen = 0;
    session.basicTraining.available = session.basicTraining.meleeAvailable = true;
    session.basicTraining.policy.exercise = BasicExercise::Melee;
    session.combat.dashingBuzzsaws = 1;
    expect(tone() == QuestHudTone::MeleeDash, "research dash warning must outrank ready notice");
    session.combat.dashingBuzzsaws = 0;
    session.hud.energy = 10.0f;
    expect(tone() == QuestHudTone::EnergyWarning, "low guard energy must outrank ready notice");
    session.hud.energy = 100.0f;
    session.movementPrompt = MovementPromptId::ReachOverhead;
    expect(tone() == QuestHudTone::Success, "brief return cue must precede ordinary coaching");
    session.saberValid = false;
    expect(tone() != QuestHudTone::Success, "stale notice must not claim readiness without a valid saber");
    session.saberValid = true;
    session.basicPlayer.interactionPaused = true;
    expect(tone() != QuestHudTone::Success, "stale notice must not claim readiness while paused");
    session.basicPlayer.interactionPaused = false;
    frame.sourceKind = static_cast<uint8_t>(TrackingSourceKind::MockSaber);
    expect(tone() != QuestHudTone::Success, "synthetic HUD must not borrow live return notice");
}
}  // namespace

int main() {
    checkReturnEdgesAndLifetime();
    checkFlickerGapsAndInvalidTime();
    checkDomainAndSourceBoundaries();
    checkActiveTransactionAndCueBudget();
    checkPresentationHistoryContinuity();
    checkQuestHudPriority();
    if (!ok) return 1;
    std::puts("PASS: tracking resume feedback (6 focused contracts)");
}
