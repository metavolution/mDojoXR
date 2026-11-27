#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

#include "gameplay/SimpleDojoMode.h"
#include "gameplay/wellness/FlowGuideMode.h"
#include "render/DojoHudComposition.h"
#include "render/QuestHudComposition.h"

namespace {
using namespace mdojo;
constexpr float kDt = 1.0f / 60.0f;
int failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

TrackingFrame atStation(FlowStation station) {
    TrackingFrame frame;
    frame.headsetTracked = frame.rightControllerTracked = frame.leftControllerTracked = 1;
    frame.headsetPose.position[1] = 1.7f;
    frame.headsetPose.orientation[3] = 1.0f;
    const auto offset = FlowGuideMode::stationOffset(station);
    frame.rightControllerPose.position[0] = offset.x;
    frame.rightControllerPose.position[1] = 1.7f + offset.y;
    frame.rightControllerPose.position[2] =
        offset.z + SaberController::kEmitterOffsetFromGrip + 0.1f;
    frame.rightControllerPose.orientation[3] = 1.0f;
    frame.leftControllerPose.position[0] = -0.2f;
    frame.leftControllerPose.position[1] = 1.6f;
    frame.leftControllerPose.position[2] = -0.3f;
    frame.leftControllerPose.orientation[3] = 1.0f;
    return frame;
}

bool contains(const HudLayout& layout, const char* text) {
    for (std::size_t i = 0; i < layout.count; ++i)
        if (std::strstr(layout.lines[i].text, text)) return true;
    return false;
}

void checkCycleAndHoldAccounting() {
    FlowGuideMode game(2);
    auto retained = makeSessionReadView(game);
    expect(retained.flowProgress.available && retained.flowProgress.cycleGoal == 2 &&
           retained.flowProgress.cycleIndex == 1 && retained.flowProgress.stationNumber == 1 &&
           retained.flowProgress.completedCycles == 0, "initial exercise progress is not available");

    for (unsigned cycle = 0; cycle < 2; ++cycle) {
        for (std::size_t i = 0; i < FlowGuideMode::kSequence.size(); ++i) {
            const auto before = makeSessionReadView(game).flowProgress;
            expect(before.stationNumber == i + 1 && before.stationCount == 8 &&
                   before.cycleIndex == cycle + 1 && before.completedCycles == cycle,
                   "station/cycle progress drifted from the authoritative sequence");
            expect(before.nextIsHold == (i == 7), "last station did not preview a hold");
            if (i < 7)
                expect(before.nextStation == FlowGuideMode::kSequence[i + 1],
                       "preview does not name the actual next station");
            game.update(0.0, kDt, kDt, atStation(FlowGuideMode::kSequence[i]));
        }
        const auto hold = makeSessionReadView(game).flowProgress;
        expect(hold.holding && !hold.complete && hold.completedCycles == cycle &&
               hold.stationNumber == 8 && !hold.nextIsHold && hold.holdProgress01 == 0.0f,
               "reaching all stations claimed completion before stillness");
        expect(hold.finalHold == (cycle == 1) &&
               hold.holdGuidance == FlowHoldGuidance::Acquiring && flowHoldPaused(hold),
               "hold acquisition or finite final-hold identity was not published");
        const auto quiet = atStation(FlowStation::Centre);
        for (int i = 0; i < 61; ++i) game.update(0.0, kDt, kDt, quiet);
        const auto earned = makeSessionReadView(game);
        expect(earned.flowProgress.holdProgress01 > 0.25f &&
               earned.flowProgress.holdProgress01 < 0.5f, "hold progress was not projected");
        char action[64];
        expect(earned.flowProgress.holdGuidance == FlowHoldGuidance::Holding &&
               !flowHoldPaused(earned.flowProgress) &&
               formatFlowGuidance(earned.flowProgress, action, sizeof(action)) &&
               std::strcmp(action, cycle == 1 ? "THEN: FLOW COMPLETE" : "THEN: CENTRE") == 0,
               "observed hold preview did not distinguish next cycle from final completion");

        auto lost = quiet;
        lost.headsetTracked = 0;
        for (int i = 0; i < 10; ++i) game.update(0.0, kDt, kDt, lost);
        expect(makeSessionReadView(game).flowProgress.holdProgress01 ==
               earned.flowProgress.holdProgress01, "dropout changed earned hold progress");
        const auto paused = makeSessionReadView(game);
        expect(paused.flowProgress.holdGuidance == FlowHoldGuidance::HeadLost &&
               flowHoldPaused(paused.flowProgress) &&
               formatFlowProgress(paused.flowProgress, action, sizeof(action)) &&
               std::strstr(action, "HOLD PAUSED "), "retained hold credit looked active after tracking loss");
        expect(composeQuestHud(paused, lost, true).lines[2].tone == QuestHudTone::RecordingWarning &&
               composeQuestHud(paused, lost, false).lines[2].tone == QuestHudTone::TrackingWarning,
               "current Flow pause guidance displaced urgent recording/tracking warnings");
        game.breakKinematicContinuity(KinematicContinuityBreak::SampleGap);
        game.update(0.0, kDt, 0.0f, quiet);
        expect(makeSessionReadView(game).flowProgress.holdProgress01 ==
               earned.flowProgress.holdProgress01, "continuity anchor manufactured progress");
        expect(flowHoldPaused(makeSessionReadView(game).flowProgress) &&
               earned.flowProgress.holdGuidance == FlowHoldGuidance::Holding,
               "reacquisition claimed an active hold or mutated a retained model");
        for (int i = 0; i < 200 && game.holding(); ++i)
            game.update(0.0, kDt, kDt, quiet);
        const auto completed = makeSessionReadView(game).flowProgress;
        expect(!completed.holding && completed.completedCycles == cycle + 1 &&
               completed.complete == (cycle == 1), "completed hold did not close exactly one cycle");
        expect(game.touches() == (cycle + 1) * 8 && game.holdsCompleted() == cycle + 1,
               "read projections changed physical exercise progress");
    }
    expect(retained.flowProgress.stationNumber == 1 && retained.flowProgress.completedCycles == 0,
           "retained progress values changed after later domain updates");
    expect(makeSessionReadView(game).flowProgress.cycleIndex == 2 &&
           makeSessionReadView(game).flowProgress.holdProgress01 == 1.0f,
           "completed exercise advertised a phantom third cycle");
    expect(std::strcmp(game.hud().levelLabel, "FLOW COMPLETE") == 0 &&
           game.hud().movementPrompt[0] == '\0',
           "completed exercise retained an active station/coaching instruction");
    expect(!makeSessionReadView(SimpleDojoMode{}).flowProgress.available,
           "Basic invented a Flow exercise");
}

void checkHostPresentationAndWarnings() {
    FlowGuideMode game;
    auto tracking = atStation(FlowStation::Centre);
    // Keep the first station active while obtaining a normal completed view.
    tracking.rightControllerPose.position[0] = 1.0f;
    game.update(0.0, kDt, kDt, tracking);
    auto session = makeSessionReadView(game);
    session.movementPrompt = MovementPromptId::None;
    const auto hud = composeQuestHud(session, tracking, false);
    expect(hud.lineCount == 3 &&
           std::strcmp(hud.lines[1].text.data(), "CYCLE 1 | STATION 1/8") == 0 &&
           std::strcmp(hud.lines[2].text.data(), "THEN: REACH OVERHEAD") == 0,
           "Quest omitted open-ended progress/preview or retained combat instructions");
    const auto desktop = composeDojoHud({
        .model = session.hud, .tracking = tracking, .framebufferExtent = {1280, 720},
        .detail = DojoHudDetail::CompactPreview, .flowProgress = &session.flowProgress,
    });
    expect(contains(desktop.layout, "CYCLE 1 | STATION 1/8") &&
           contains(desktop.layout, "THEN: REACH OVERHEAD"), "compact desktop omitted Flow guidance");

    expect(composeQuestHud(session, tracking, true).lines[2].tone == QuestHudTone::RecordingWarning,
           "Flow guidance displaced recording failure");
    auto lost = tracking;
    lost.headsetTracked = 0;
    expect(composeQuestHud(session, lost, false).lines[2].tone == QuestHudTone::TrackingWarning,
           "Flow guidance displaced head loss");
    lost = tracking;
    lost.rightControllerTracked = 0;
    expect(composeQuestHud(session, lost, false).lines[2].tone == QuestHudTone::TrackingWarning,
           "Flow guidance displaced saber loss");
    const auto recovery = composeDojoHud({
        .model = session.hud, .tracking = tracking, .framebufferExtent = {1280, 720},
        .detail = DojoHudDetail::CompactPreview, .presentationRecovery = true,
        .flowProgress = &session.flowProgress,
    });
    expect(recovery.noticeAdmission.presentationRecovery && !contains(recovery.layout, "THEN:"),
           "desktop recovery lost priority over route guidance");

    session.flowProgress.complete = true;
    session.flowProgress.completedCycles = 2;
    session.movementPrompt = MovementPromptId::ReachOverhead;
    const auto complete = composeQuestHud(session, tracking, false);
    expect(complete.lineCount == 2 && complete.lines[0].tone == QuestHudTone::Success &&
           std::strstr(complete.lines[1].text.data(), "2 CYCLES + HOLDS"),
           "completed Flow retained a next-action prompt or hid completion");
}

void checkBoundedFormattingAndBilateralPreview() {
    FlowGuideMode game;
    game.setSessionTuning({.symmetryEmphasis = 1.0f});
    for (std::size_t i = 0; i < 7; ++i)
        game.update(0.0, kDt, kDt, atStation(FlowGuideMode::kSequence[i]));
    const auto model = makeSessionReadView(game).flowProgress;
    char text[64];
    expect(model.nextIsHold && model.bilateralHold &&
           formatFlowNextAction(model, text, sizeof(text)) &&
           std::strcmp(text, "THEN: HOLD BOTH HANDS STILL") == 0,
           "symmetry-focused last station previewed a one-hand hold");
    char tiny[4] = "old";
    expect(!formatFlowProgress(model, tiny, sizeof(tiny)) && tiny[0] == '\0',
           "truncated progress was submitted");
    expect(!formatFlowNextAction(model, tiny, sizeof(tiny)) && tiny[0] == '\0',
           "truncated action was submitted");
    expect(!formatFlowProgress(model, nullptr, 4) &&
           !formatFlowNextAction(model, text, 0), "unavailable output buffer was accepted");
    expect(!formatFlowProgress({}, text, sizeof(text)) && text[0] == '\0',
           "unavailable exercise retained stale text");

    auto extreme = model;
    extreme.cycleIndex = extreme.cycleGoal = std::numeric_limits<uint32_t>::max();
    expect(formatFlowProgress(extreme, text, sizeof(text)), "bounded counters truncated progress");
    extreme.holding = true;
    extreme.holdGuidance = FlowHoldGuidance::Holding;
    extreme.holdProgress01 = std::numeric_limits<float>::quiet_NaN();
    expect(formatFlowProgress(extreme, text, sizeof(text)) && std::strstr(text, "HOLD 0%"),
           "non-finite presentation progress reached integer conversion");
}

void checkCorrectiveGuidanceAcrossHosts() {
    FlowGuideMode game(1);
    game.setSessionTuning({.symmetryEmphasis = 1.0f});
    for (const auto station : FlowGuideMode::kSequence)
        game.update(0.0, kDt, kDt, atStation(station));
    expect(game.holding(), "correction fixture did not enter a bilateral hold");
    auto quiet = atStation(FlowStation::Centre);
    for (int i = 0; i < 3; ++i) game.update(0.0, kDt, kDt, quiet);

    auto checkCurrent = [&](const TrackingFrame& frame, FlowHoldGuidance guidance,
                            const char* text) {
        const auto input = frame;
        game.update(0.0, kDt, kDt, frame);
        auto view = makeSessionReadView(game);
        expect(std::memcmp(&input, &frame, sizeof(frame)) == 0,
               "current-guidance projection modified canonical input");
        expect(view.flowProgress.holdGuidance == guidance &&
               flowNeedsCurrentGuidance(view.flowProgress) && flowHoldPaused(view.flowProgress),
               "mode-owned correction was not copied into the shared model");
        // A generic analytics nudge must not displace a specific exercise correction.
        view.movementPrompt = MovementPromptId::ReachOverhead;
        const auto quest = composeQuestHud(view, frame, false);
        expect(quest.lineCount == 3 && std::strcmp(quest.lines[2].text.data(), text) == 0 &&
               quest.lines[2].tone == QuestHudTone::MovementPrompt,
               "Quest preview/analytics nudge displaced the current correction");
        const auto desktop = composeDojoHud({
            .model = view.hud, .tracking = frame, .framebufferExtent = {1280, 720},
            .movementPrompt = view.movementPrompt, .detail = DojoHudDetail::CompactPreview,
            .flowProgress = &view.flowProgress,
        });
        expect(contains(desktop.layout, text) && !contains(desktop.layout, "THEN:"),
               "desktop omitted the current correction or kept its route preview");
        expect(composeQuestHud(view, frame, true).lines[2].tone == QuestHudTone::RecordingWarning,
               "current correction displaced recording failure");
        expect(game.holding() && game.holdsCompleted() == 0 &&
               game.touches() == FlowGuideMode::kSequence.size(),
               "presenting a correction changed exercise outcomes");
    };

    auto right = quiet;
    right.rightControllerPose.position[0] += 0.01f;
    checkCurrent(right, FlowHoldGuidance::SteadySaber, "NOW: STEADY SABER");
    game.update(0.0, kDt, kDt, right);
    auto both = right;
    both.rightControllerPose.position[0] += 0.01f;
    both.leftControllerPose.position[0] += 0.01f;
    checkCurrent(both, FlowHoldGuidance::SteadyBoth, "NOW: STEADY BOTH HANDS");
    game.update(0.0, kDt, kDt, both);
    auto left = both;
    left.leftControllerPose.position[0] += 0.01f;
    checkCurrent(left, FlowHoldGuidance::SteadyOffHand, "NOW: STEADY OFFHAND");
    game.update(0.0, kDt, kDt, left);
    auto away = left;
    away.rightControllerPose.position[0] += 0.30f;
    checkCurrent(away, FlowHoldGuidance::ReturnToCentre, "NOW: RETURN TO CENTRE");
    auto lowered = away;
    lowered.leftControllerPose.position[1] =
        1.7f - BodyPosture::kOffHandGuardRaiseBandM - 0.05f;
    checkCurrent(lowered, FlowHoldGuidance::RaiseOffHand, "NOW: RAISE OFFHAND");

    // The same mode-owned off-hand wait is actionable during reach stations.
    FlowGuideMode reach;
    reach.setSessionTuning({.symmetryEmphasis = 1.0f});
    reach.update(0.0, kDt, kDt, atStation(FlowStation::Centre));
    auto overhead = atStation(FlowStation::Overhead);
    overhead.leftControllerTracked = 0;
    reach.update(0.0, kDt, kDt, overhead);
    const auto waiting = makeSessionReadView(reach);
    char action[64];
    expect(!waiting.flowProgress.holding && waiting.flowProgress.waitingForOffHand &&
           flowNeedsCurrentGuidance(waiting.flowProgress) &&
           formatFlowGuidance(waiting.flowProgress, action, sizeof(action)) &&
           std::strcmp(action, "NOW: RAISE OFFHAND") == 0 && reach.touches() == 1,
           "unready bilateral reach advertised a future station");
}

void checkPauseFormattingAndFinality() {
    FlowProgressModel model;
    model.available = model.holding = true;
    model.holdProgress01 = 0.375f;
    char text[64];
    struct PauseCase { FlowHoldGuidance guidance; const char* text; };
    for (const auto& pause : {
            PauseCase{FlowHoldGuidance::None, "PAUSED: ACQUIRING STILLNESS"},
            PauseCase{FlowHoldGuidance::Acquiring, "PAUSED: ACQUIRING STILLNESS"},
            PauseCase{FlowHoldGuidance::Turning, "PAUSED: FINISH TURNING"},
            PauseCase{FlowHoldGuidance::HeadLost, "PAUSED: HEAD TRACKING LOST"},
            PauseCase{FlowHoldGuidance::SaberLost, "PAUSED: SABER TRACKING LOST"},
            PauseCase{FlowHoldGuidance::OffHandLost, "PAUSED: LEFT TRACKING LOST"}}) {
        model.holdGuidance = pause.guidance;
        expect(formatFlowGuidance(model, text, sizeof(text)) &&
               std::strcmp(text, pause.text) == 0 && flowHoldPaused(model),
               "pause reason did not replace anticipatory route text");
        expect(formatFlowProgress(model, text, sizeof(text)) &&
               std::strstr(text, "HOLD PAUSED 37%"), "pause reason lost retained hold credit");
        char tiny[4] = "old";
        expect(!formatFlowGuidance(model, tiny, sizeof(tiny)) && tiny[0] == '\0',
               "truncated correction left stale or partial text");
    }
    model.holdGuidance = static_cast<FlowHoldGuidance>(255);
    expect(!formatFlowGuidance(model, text, sizeof(text)) && text[0] == '\0',
           "unknown hold guidance manufactured an instruction");
    model.holdGuidance = FlowHoldGuidance::Holding;
    model.finalHold = false;
    expect(formatFlowGuidance(model, text, sizeof(text)) &&
           std::strcmp(text, "THEN: CENTRE") == 0, "open-ended hold advertised a finite finish");
    model.finalHold = true;
    expect(formatFlowGuidance(model, text, sizeof(text)) &&
           std::strcmp(text, "THEN: FLOW COMPLETE") == 0, "final hold previewed an extra station");
    model.complete = true;
    expect(!flowNeedsCurrentGuidance(model) && !flowHoldPaused(model) &&
           !formatFlowGuidance(model, text, sizeof(text)) && text[0] == '\0',
           "completed exercise retained a corrective action");
    expect(!formatFlowGuidance(model, nullptr, 64) && !formatFlowGuidance(model, text, 0),
           "current-guidance formatter accepted an absent buffer");
}
} // namespace

int main() {
    checkCycleAndHoldAccounting();
    checkHostPresentationAndWarnings();
    checkBoundedFormattingAndBilateralPreview();
    checkCorrectiveGuidanceAcrossHosts();
    checkPauseFormattingAndFinality();
    if (failures) return 1;
    std::puts("flow progress contract ok");
    return 0;
}
