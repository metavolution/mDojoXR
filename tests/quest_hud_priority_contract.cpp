#include <cstdio>
#include <cstring>
#include <limits>
#include <utility>

#include "render/DojoHudComposition.h"
#include "render/PracticeRoundVisual.h"
#include "render/QuestHudLayout.h"
#include "render/QuestHudDraw.h"

namespace {
using namespace mdojo;
bool ok = true;
void expect(bool value, const char* message) {
    if (!value) {
        ok = false;
        std::fprintf(stderr, "FAIL: %s\n", message);
    }
}

TrackingFrame tracked() {
    TrackingFrame frame;
    frame.headsetTracked = frame.leftControllerTracked = frame.rightControllerTracked = 1;
    return frame;
}

SessionReadView basic() {
    SessionReadView session;
    session.basicPlayer.available = session.basicDrill.available = true;
    session.saberValid = true;
    session.combat.available = true;
    session.hud.energy = session.hud.maxEnergy = 100.0f;
    return session;
}

void addPositiveFeedback(SessionReadView& session) {
    session.basicDrill.completionFlash01 = session.basicDrill.phaseFlash01 = 1.0f;
    session.basicDrill.completedDrills = 2;
    session.practiceRound.available = true;
    session.practiceRound.completionFlash01 = 1.0f;
    session.practiceRound.completedRounds = 3;
    session.movementPrompt = MovementPromptId::ReachOverhead;
    session.combat.returningBolts = 1;
    session.combat.modeledArcadeCutFlashes = session.combat.ungradedMeleeStops = 1;
}

QuestExerciseSwitchView controlNotice() {
    return {.enabled = true, .notice = true,
            .requested = BasicExercise::Melee, .request = BasicTrainingRequest::Queued};
}

QuestHudTone status(const SessionReadView& session,
                    const QuestExerciseSwitchView& control = {}) {
    const auto hud = composeQuestHud(session, tracked(), false, control, {}, {.visible = true});
    expect(hud.lineCount == 3, "Basic HUD must stay within its existing three-line layout");
    return hud.lines[hud.lineCount - 1].tone;
}

void checkOutputLayout() {
    QuestHudLine line;
    for (const auto scale : {1.0f, 0.75f, 0.5f}) {
        const auto p = questHudPlacement(line, static_cast<unsigned>(1680 * scale),
                                        static_cast<unsigned>(1760 * scale));
        expect(std::abs(p.x / scale - line.x) < 0.0001f &&
               std::abs(p.y / scale - line.y) < 0.0001f &&
               std::abs(p.size / scale - line.size) < 0.0001f &&
               std::abs(p.shadowOffset / scale - 1.6f) < 0.0001f,
               "all HUD dimensions must retain reference-canvas proportions");
    }
    const auto narrow = questHudPlacement(line, 840, 1760);
    expect(narrow.size == line.size * 0.5f && narrow.y == line.y * 0.5f,
           "nonmatching aspect must fit uniformly without stretching glyphs");
    expect(questHudPlacement(line, 0, 1760).size == 0 &&
           questHudPlacement(line, 1680, 0).size == 0,
           "unavailable output must resolve to zero-sized layout");

    // Measured bounds are the complete glyph quads at one pixel of text size.
    // Include a negative bearing and shadow in the shared-eye fit.
    for (const auto& extent : {std::pair{1680u, 1760u}, std::pair{840u, 1760u},
                              std::pair{2064u, 2208u}}) {
        constexpr mgfx::vk::TextHorizontalBounds bounds{-0.5f, 90.0f, true};
        const auto fit = questHudPlacement(line, extent.first, extent.second, bounds);
        const float scale = std::min(static_cast<float>(extent.first) / 1680.0f,
                                     static_cast<float>(extent.second) / 1760.0f);
        expect(fit.size > 0.0f && fit.size < line.size * scale &&
               fit.x + fit.size * bounds.left >= 34.0f * scale - 0.01f &&
               fit.x + fit.size * bounds.right + fit.shadowOffset <=
                   static_cast<float>(extent.first) - 34.0f * scale + 0.01f,
               "long measured HUD line must fit the common eye extent");
        const auto shortLine = questHudPlacement(line, extent.first, extent.second,
            mgfx::vk::TextHorizontalBounds{0.0f, 5.0f, true});
        expect(shortLine.size == line.size * scale,
               "short measured HUD line must retain its authored size");
    }
    expect(questHudPlacement(line, 1680, 1760, mgfx::vk::TextHorizontalBounds{
               0.0f, std::numeric_limits<float>::quiet_NaN(), true}).size == line.size &&
           questHudPlacement(line, 1680, 1760, std::nullopt).size == line.size,
           "unavailable font measurements must retain the existing layout");
}

void checkFontQuadBounds() {
    std::array<mgfx::vk::FontGlyph, mgfx::vk::kFontNumChars> glyphs{};
    auto& space = glyphs[' ' - mgfx::vk::kFontFirstChar];
    space.xadvance = 4.0f;
    auto& a = glyphs['A' - mgfx::vk::kFontFirstChar];
    a.xoff = -2.0f; a.quadW = 8.0f; a.quadH = 5.0f; a.xadvance = 6.0f;
    auto& b = glyphs['B' - mgfx::vk::kFontFirstChar];
    b.xoff = 1.0f; b.quadW = 5.0f; b.quadH = 8.0f; b.xadvance = 7.0f;
    const auto negative = mgfx::vk::measureTextHorizontalBounds("A", glyphs);
    expect(negative.hasInk && negative.left == -2.0f && negative.right == 6.0f,
           "glyph bounds must include negative bearings and full quad width");
    const auto mixed = mgfx::vk::measureTextHorizontalBounds(" A\tB\nB", glyphs);
    expect(mixed.hasInk && mixed.left == 1.0f && mixed.right == 20.0f,
           "glyph bounds must match fallback spacing and newline cursor reset");
    expect(!mgfx::vk::measureTextHorizontalBounds(" \t\n", glyphs).hasInk,
           "whitespace without drawable quads must have no ink bounds");
}

void checkCombatCueHighlight() {
    for (const auto tone : {QuestHudTone::Threat, QuestHudTone::Charge, QuestHudTone::MeleeDash}) {
        const auto base = questHudToneColor(tone);
        const auto start = questHudAnimatedToneColor(tone, 0.0);
        const auto peak = questHudAnimatedToneColor(tone, 0.8);
        const auto repeat = questHudAnimatedToneColor(tone, 1.6);
        expect(start == base && std::abs(repeat.r - start.r) < 1e-6f &&
                   std::abs(repeat.g - start.g) < 1e-6f &&
                   std::abs(repeat.b - start.b) < 1e-6f,
               "combat highlight must begin at the original color and repeat deterministically");
        expect(peak.r >= base.r && peak.g >= base.g && peak.b >= base.b &&
                   peak.r <= 1.0f && peak.g <= 1.0f && peak.b <= 1.0f &&
                   peak.a == base.a && peak != base,
               "combat highlight must remain bounded and preserve alpha");
        expect(questHudAnimatedToneColor(tone, std::numeric_limits<double>::infinity()) == base &&
                   questHudAnimatedToneColor(tone, std::numeric_limits<double>::quiet_NaN()) == base,
               "unavailable time must retain the static combat color");
    }
    for (const auto tone : {QuestHudTone::Primary, QuestHudTone::TrackingWarning,
                            QuestHudTone::RecordingWarning, QuestHudTone::Recovery}) {
        expect(questHudAnimatedToneColor(tone, 0.8) == questHudToneColor(tone),
               "routine and tracking/recording warnings must not animate");
    }
    struct Sink {
        std::array<mgfx::math::vec4, 2> colors{};
        unsigned calls = 0;
        void drawText(std::string_view, mgfx::math::vec2, float, const mgfx::math::vec4& color) {
            if (calls < colors.size()) colors[calls] = color;
            ++calls;
        }
    };
    QuestHudComposition hud;
    hud.append(118, 25, QuestHudTone::Threat, "%s", "INCOMING");
    Sink sink;
    drawQuestHud(sink, hud, 1680, 1760,
                 [](std::string_view) { return std::optional<mgfx::vk::TextHorizontalBounds>{}; }, 0.8);
    expect(sink.calls == 2 && sink.colors[1] == questHudAnimatedToneColor(QuestHudTone::Threat, 0.8) &&
               sink.colors[0] == mgfx::math::vec4(0.004f, 0.008f, 0.014f, 0.96f),
           "HUD submission must animate only the foreground and keep its existing shadow");
}

void checkDefaultBasicRegression() {
    auto session = basic();
    addPositiveFeedback(session);
    session.combat.incomingBolts = 1;
    expect(status(session) == QuestHudTone::Threat,
           "default Basic incoming bolt must displace drill-complete congratulations");
    session.combat.incomingBolts = 0;
    session.combat.chargingMarksmen = 1;
    expect(status(session) == QuestHudTone::Charge,
           "default Basic charge must displace drill-complete congratulations");
    session.basicDrill.available = false;
    expect(status(session) == QuestHudTone::Charge,
           "charge must also displace practice-round congratulations");
}

void checkUntrackedLeftGuardGuidance() {
    auto session = basic();
    auto tracking = tracked();
    tracking.leftControllerTracked = 0;
    constexpr const char* fallback = "LEFT UNTRACKED - DEFLECT WITH SABER";
    const auto lastLine = [&](bool recordingFailed = false) {
        const auto hud = composeQuestHud(session, tracking, recordingFailed);
        return hud.lineCount ? hud.lines[hud.lineCount - 1] : QuestHudLine{};
    };
    const auto hasFallback = [&](bool recordingFailed = false) {
        const auto line = lastLine(recordingFailed);
        return std::strcmp(line.text.data(), fallback) == 0;
    };

    expect(hasFallback(), "Basic must offer saber defense when the left controller is untracked");
    tracking.leftControllerTracked = 1;
    expect(std::strcmp(lastLine().text.data(), "SWING RIGHT SABER   RAISE LEFT TO BLOCK") == 0,
           "tracked left controller must keep the existing Basic guidance");
    tracking.leftControllerTracked = 0;
    for (const auto prompt : {MovementPromptId::OffHandPassive, MovementPromptId::HandAsymmetry}) {
        session.movementPrompt = prompt;
        expect(hasFallback(), "untracked left controller must replace stale off-hand coaching");
    }
    session.movementPrompt = MovementPromptId::ReachOverhead;
    expect(lastLine().tone == QuestHudTone::MovementPrompt && !hasFallback(),
           "unrelated live movement coaching must retain priority");
    session.movementPrompt = MovementPromptId::None;
    session.basicDrill.focus = BasicDrillFocus::Symmetry;
    session.basicDrill.focusStrength01 = 1.0f;
    session.basicDrill.phase = BasicDrillPhase::Defense;
    expect(hasFallback(), "symmetry focus must not request an untracked off-hand guard");
    tracking.leftControllerTracked = 1;
    expect(std::strcmp(lastLine().text.data(), "FOCUS: OFF-HAND BLOCKS") == 0,
           "restored left tracking must restore normal symmetry guidance");
    tracking.leftControllerTracked = 0;
    session.basicDrill.focus = BasicDrillFocus::None;
    session.basicDrill.focusStrength01 = 0.0f;
    session.combat.incomingBolts = 1;
    expect(lastLine().tone == QuestHudTone::Threat && !hasFallback(),
           "incoming attacks must retain priority over off-hand guidance");
    session.combat.incomingBolts = 0;
    session.hud.energy = 10.0f;
    expect(lastLine().tone == QuestHudTone::EnergyWarning && !hasFallback(),
           "low energy must retain priority over off-hand guidance");
    session.hud.energy = 100.0f;
    expect(lastLine(true).tone == QuestHudTone::RecordingWarning && !hasFallback(true),
           "recording failure must retain priority over off-hand guidance");
    tracking.rightControllerTracked = 0;
    expect(lastLine().tone == QuestHudTone::TrackingWarning && !hasFallback(),
           "right-controller loss must retain priority over off-hand guidance");
    tracking.rightControllerTracked = 1;
    session.basicPlayer.recovering = true;
    expect(lastLine().tone == QuestHudTone::Recovery && !hasFallback(),
           "recovery must retain priority over off-hand guidance");
    session.basicPlayer.recovering = false;
    session.basicPlayer.interactionPaused = true;
    expect(!hasFallback(), "paused Basic must not offer a new defense instruction");
    session.basicPlayer.interactionPaused = false;
    session.saberValid = false;
    expect(!hasFallback(), "an invalid saber must not be offered as a fallback");
    session.saberValid = true;
    session.basicTraining.available = session.basicTraining.meleeAvailable = true;
    expect(!hasFallback(), "research exercises must retain their own guidance");
    session.basicTraining.available = session.basicTraining.meleeAvailable = false;
    session.combat.available = false;
    expect(!hasFallback(), "the Basic saber defense hint requires a combat view");
    session.combat.available = true;
    session.runComplete = true;
    expect(!hasFallback(), "completed runs must not offer a new defense instruction");
    expect(tracking.leftControllerTracked == 0 && session.saberValid &&
               session.basicDrill.focus == BasicDrillFocus::None,
           "HUD guidance must not change tracking or curriculum state");
}

void checkUnavailableSaberGuidance() {
    auto session = basic();
    auto& drill = session.basicDrill;
    drill.phase = BasicDrillPhase::Mixed;
    drill.targetHitGoal = 3;
    drill.targetHits = 2;
    drill.defenseGoal = 2;
    drill.defenses = 1;
    const auto tracking = tracked();
    session.saberValid = false;
    const auto hud = composeQuestHud(session, tracking, false);
    expect(hud.lineCount == 3 && hud.lines[2].tone == QuestHudTone::ControlHint &&
               std::strcmp(hud.lines[2].text.data(), "SABER UNAVAILABLE") == 0,
           "invalid Basic saber must replace the mixed action invitation");
    expect(drill.targetHits == 2 && drill.defenses == 1 && !session.saberValid,
           "unavailable saber guidance must not mutate the completed session view");
    session.movementPrompt = MovementPromptId::ReachOverhead;
    expect(std::strcmp(composeQuestHud(session, tracking, false).lines[2].text.data(),
                       "SABER UNAVAILABLE") == 0,
           "unavailable saber must suppress stale live movement invitations");
    session.movementPrompt = MovementPromptId::None;
    session.combat.incomingBolts = 1;
    expect(composeQuestHud(session, tracking, false).lines[2].tone == QuestHudTone::Threat,
           "incoming threat must outrank unavailable saber status");
    session.combat.incomingBolts = 0;
    expect(composeQuestHud(session, tracking, true).lines[2].tone == QuestHudTone::RecordingWarning,
           "recording warning must outrank unavailable saber status");
    session.hud.energy = 10.0f;
    expect(composeQuestHud(session, tracking, false).lines[2].tone == QuestHudTone::EnergyWarning,
           "energy warning must outrank unavailable saber status");
    session.hud.energy = 100.0f;
    drill.phaseFlash01 = 1.0f;
    expect(std::strcmp(composeQuestHud(session, tracking, false).lines[2].text.data(),
                       "MIXED PHASE") == 0,
           "phase transition notice must outrank unavailable saber status");
    drill.phaseFlash01 = 0.0f;
    auto lost = tracking;
    lost.rightControllerTracked = 0;
    expect(composeQuestHud(session, lost, false).lines[2].tone == QuestHudTone::TrackingWarning,
           "controller tracking warning must outrank unavailable saber status");
    session.basicPlayer.interactionPaused = true;
    expect(composeQuestHud(session, tracking, false).lineCount == 2,
           "paused Basic must suppress unavailable saber guidance");
    session.basicPlayer.interactionPaused = false;
    session.runComplete = true;
    expect(composeQuestHud(session, tracking, false).lineCount == 2,
           "completed Basic must suppress unavailable saber guidance");
    session.runComplete = false;
    session.basicTraining.available = session.basicTraining.meleeAvailable = true;
    expect(std::strcmp(composeQuestHud(session, tracking, false).lines[2].text.data(),
                       "SABER UNAVAILABLE") != 0,
           "research exercises must retain their own guidance");
    session.basicTraining.available = session.basicTraining.meleeAvailable = false;
    session.saberValid = true;
    expect(std::strcmp(composeQuestHud(session, tracking, false).lines[2].text.data(),
                       "MIXED: 1 CREDIT EACH - REACH/DEFEND") == 0,
           "recovered saber must restore existing mixed guidance");
}

void checkThreatsAcrossResearchBlocks() {
    bool warningsWin = true;
    bool receiptsSurvive = true;
    for (const auto exercise : {BasicExercise::Deflection, BasicExercise::Melee, BasicExercise::Mixed}) {
        auto session = basic();
        session.basicTraining.available = session.basicTraining.meleeAvailable = true;
        session.basicTraining.policy.exercise = exercise;
        addPositiveFeedback(session);
        for (bool incoming : {false, true}) {
            session.combat.incomingBolts = incoming ? 1 : 0;
            session.combat.chargingMarksmen = incoming ? 0 : 1;
            for (bool holding : {false, true}) {
                auto control = controlNotice();
                control.notice = !holding;
                control.holding = holding;
                control.holdProgress01 = 0.5f;
                const auto hud = composeQuestHud(session, tracked(), false, control, {}, {.visible = true});
                warningsWin &= hud.lineCount == 3 && hud.lines[2].tone ==
                    (incoming ? QuestHudTone::Threat : QuestHudTone::Charge);
                receiptsSurvive &= std::strstr(hud.lines[0].text.data(),
                    holding ? "A 50% TO" : "QUEUED MELEE") != nullptr;
                expect(session.basicTraining.policy.exercise == exercise &&
                       session.basicDrill.completedDrills == 2,
                       "HUD priority must not mutate exercise or completed curriculum truth");
            }
        }
    }
    expect(warningsWin, "research control/positive feedback must not hide a Deflection, Melee or Mixed threat");
    expect(receiptsSurvive, "existing header receipt must survive when a combat warning owns the status slot");
}

void checkResearchSpecificity() {
    auto session = basic();
    session.basicTraining.available = session.basicTraining.meleeAvailable = true;
    session.basicTraining.policy.exercise = BasicExercise::Mixed;
    addPositiveFeedback(session);
    session.combat.incomingBolts = session.combat.dashingBuzzsaws = 1;
    QuestThreatAttentionView attention;
    attention.supplied = true;
    attention.assessment.projectionAvailable = true;
    attention.assessment.boltNear = attention.assessment.dashNear = true;
    attention.priority = QuestMixedThreatPriority::BothNear;
    auto hud = composeQuestHud(session, tracked(), false, controlNotice(), attention, {.visible = true});
    expect(hud.lineCount == 3 && hud.lines[2].tone == QuestHudTone::MeleeDash &&
           std::strstr(hud.lines[2].text.data(), "BOLT + BUZZSAW CLOSE"),
           "priority repair must retain supplied simultaneous-threat emphasis");
    attention.priority = QuestMixedThreatPriority::BoltFirst;
    hud = composeQuestHud(session, tracked(), false, controlNotice(), attention);
    expect(hud.lines[2].tone == QuestHudTone::Threat &&
           std::strstr(hud.lines[2].text.data(), "BOLT NEAR"),
           "priority repair must retain supplied bolt-first attention");
    session.combat.incomingBolts = session.combat.dashingBuzzsaws = 0;
    session.combat.revvingBuzzsaws = session.combat.chargingMarksmen = 1;
    expect(status(session, controlNotice()) == QuestHudTone::MeleeRev,
           "combined rev/charge must retain its existing research warning");
}

void checkEnergyAndCriticalWarnings() {
    auto session = basic();
    addPositiveFeedback(session);
    session.hud.energy = 15.0f;
    expect(status(session) == QuestHudTone::EnergyWarning,
           "low energy must displace completion and positive return-shot feedback");
    expect(status(session, controlNotice()) == QuestHudTone::EnergyWarning,
           "low energy must displace a control receipt");
    session.basicTraining.available = session.basicTraining.meleeAvailable = true;
    session.basicTraining.policy.exercise = BasicExercise::Mixed;
    expect(status(session, controlNotice()) == QuestHudTone::EnergyWarning,
           "low energy must displace arcade cut and interception congratulations");
    const auto frame = tracked();
    auto hud = composeQuestHud(session, frame, false, controlNotice());
    expect(!std::strstr(hud.lines[0].text.data(), "QUEUED"),
           "control header mirroring must not intrude on energy warning status");

    session.combat.incomingBolts = 1;
    expect(status(session) == QuestHudTone::Threat, "active attacks must retain priority over energy");
    session.basicPlayer.recovering = true;
    expect(status(session) == QuestHudTone::Recovery, "health recovery must outrank combat");
    auto missing = frame;
    missing.rightControllerTracked = 0;
    hud = composeQuestHud(session, missing, false, controlNotice());
    expect(hud.lines[2].tone == QuestHudTone::TrackingWarning &&
           std::strstr(hud.lines[2].text.data(), "RIGHT CONTROLLER LOST"),
           "right tracking loss must outrank health/combat");
    missing.headsetTracked = 0;
    hud = composeQuestHud(session, missing, false, controlNotice());
    expect(std::strstr(hud.lines[2].text.data(), "HEAD TRACKING LOST"),
           "head tracking loss must retain priority over right loss");
    hud = composeQuestHud(session, missing, true, controlNotice());
    expect(hud.lines[2].tone == QuestHudTone::RecordingWarning,
           "recording failure must retain the first warning slot");
}

void checkNonurgentFeedbackSurvives() {
    auto session = basic();
    session.basicDrill.completionFlash01 = 1.0f;
    session.basicDrill.completedDrills = 1;
    expect(status(session) == QuestHudTone::Success, "quiet drill completion must remain visible");
    expect(status(session, controlNotice()) == QuestHudTone::ExerciseSelection,
           "quiet exercise receipt must retain priority over congratulations");
    session.basicDrill.available = false;
    session.practiceRound.available = true;
    session.practiceRound.completionFlash01 = 1.0f;
    session.practiceRound.completedRounds = 1;
    expect(status(session) == QuestHudTone::Success, "quiet practice-round completion must remain visible");
    session = basic();
    session.combat.returningBolts = 1;
    expect(status(session) == QuestHudTone::ReturnShot, "positive return shot must remain available");
    session.combat.returningBolts = 0;
    const auto hud = composeQuestHud(session, tracked(), false, {}, {}, {.visible = true});
    expect(std::strstr(hud.lines[2].text.data(), "TRACKING READY"),
           "recent tracking-return notice must remain available when no higher status owns the slot");
    session.basicTraining.available = session.basicTraining.meleeAvailable = true;
    session.basicTraining.policy.exercise = BasicExercise::Melee;
    session.combat.modeledArcadeCutFlashes = 1;
    expect(status(session) == QuestHudTone::ArcadeCut, "quiet model-cut acknowledgement must survive");
    session.combat.modeledArcadeCutFlashes = 0;
    session.combat.ungradedMeleeStops = 1;
    expect(status(session) == QuestHudTone::MeleeStopped, "quiet non-cut interception acknowledgement must survive");
}

void checkHoldProgressAlwaysBounded() {
    auto session = basic();
    session.basicTraining.available = session.basicTraining.meleeAvailable = true;
    session.basicTraining.policy.exercise = BasicExercise::Mixed;
    QuestExerciseSwitchView control{.enabled = true, .holding = true};
    const struct { float progress; unsigned percent; } cases[] = {
        {-0.5f, 0}, {1.5f, 100}, {0.505f, 50}, {0.0f, 0}, {1.0f, 100},
        {std::numeric_limits<float>::quiet_NaN(), 0},
        {std::numeric_limits<float>::infinity(), 0},
        {-std::numeric_limits<float>::infinity(), 0},
    };
    for (const auto& test : cases) {
        control.holdProgress01 = test.progress;
        session.combat.incomingBolts = 0;
        const auto statusHud = composeQuestHud(session, tracked(), false, control);
        char expected[32];
        std::snprintf(expected, sizeof(expected), "HOLD RIGHT A %u%%", test.percent);
        expect(statusHud.lineCount == 3 && statusHud.lines[2].tone == QuestHudTone::ExerciseSelection &&
               std::strstr(statusHud.lines[2].text.data(), expected),
               "held-button status must format only finite, bounded progress percentages");
        session.combat.incomingBolts = 1;
        const auto warningHud = composeQuestHud(session, tracked(), false, control);
        std::snprintf(expected, sizeof(expected), "A %u%% TO", test.percent);
        expect(warningHud.lineCount == 3 && warningHud.lines[2].tone == QuestHudTone::Threat &&
               std::strstr(warningHud.lines[0].text.data(), expected),
               "mirrored hold percentage must agree with status without displacing a warning");
    }
}

void checkMixedDrillRemainingGoal() {
    auto session = basic();
    auto& drill = session.basicDrill;
    drill.phase = BasicDrillPhase::Mixed;
    drill.targetHitGoal = 3;
    drill.defenseGoal = 2;
    drill.targetHits = 3;
    drill.defenses = 1;
    auto hud = composeQuestHud(session, tracked(), false);
    expect(hud.lineCount == 3 && hud.lines[2].tone == QuestHudTone::DefensePhase &&
           std::strcmp(hud.lines[2].text.data(), "MIXED: DEFEND - 1 CREDIT LEFT") == 0,
           "mixed target goal must identify the last defense credit");
    drill.defenses = 0;
    hud = composeQuestHud(session, tracked(), false);
    expect(hud.lines[2].tone == QuestHudTone::DefensePhase &&
           std::strcmp(hud.lines[2].text.data(), "MIXED: TARGET GOAL MET - DEFEND") == 0,
           "multiple defense credits must retain general guidance");
    drill.targetHits = 2;
    drill.defenses = 2;
    hud = composeQuestHud(session, tracked(), false);
    expect(hud.lines[2].tone == QuestHudTone::ReachPhase &&
           std::strcmp(hud.lines[2].text.data(), "MIXED: REACH - 1 CREDIT LEFT") == 0,
           "mixed defense goal must identify the last reach credit");
    drill.defenses = 3; // Adaptive progress may exceed the goal.
    hud = composeQuestHud(session, tracked(), false);
    expect(hud.lines[2].tone == QuestHudTone::ReachPhase &&
           std::strcmp(hud.lines[2].text.data(), "MIXED: REACH - 1 CREDIT LEFT") == 0,
           "an overshot defense goal must retain the remaining reach cue");
    drill.targetHits = 1;
    drill.defenses = 2;
    hud = composeQuestHud(session, tracked(), false);
    expect(hud.lines[2].tone == QuestHudTone::ReachPhase &&
           std::strcmp(hud.lines[2].text.data(), "MIXED: DEFENSE GOAL MET - REACH") == 0,
           "mixed defense goal must identify the remaining reach work");

    drill.targetHits = 0;
    drill.defenses = 0;
    hud = composeQuestHud(session, tracked(), false);
    expect(hud.lineCount == 3 && hud.lines[2].tone == QuestHudTone::MixedPhase &&
           std::strcmp(hud.lines[2].text.data(), "MIXED: REACH AND DEFEND") == 0,
           "two unfinished mixed goals must share the quiet mixed guidance slot");
    drill.targetHits = 2;
    drill.defenses = 1;
    hud = composeQuestHud(session, tracked(), false);
    expect(hud.lineCount == 3 && hud.lines[2].tone == QuestHudTone::MixedPhase &&
           std::strcmp(hud.lines[2].text.data(), "MIXED: 1 CREDIT EACH - REACH/DEFEND") == 0,
           "nearly complete mixed goals must show one remaining credit for each objective");
    auto missingLeft = tracked();
    missingLeft.leftControllerTracked = 0;
    expect(std::strcmp(composeQuestHud(session, missingLeft, false).lines[2].text.data(),
                       "MIXED: 1 CREDIT EACH - REACH/DEFEND") == 0,
           "saber defense remains available without left-controller tracking");
    expect(composeQuestHud(session, tracked(), true).lines[2].tone == QuestHudTone::RecordingWarning,
           "recording warnings must outrank the mixed near-completion hint");
    auto missingHead = tracked();
    missingHead.headsetTracked = 0;
    expect(composeQuestHud(session, missingHead, false).lines[2].tone == QuestHudTone::TrackingWarning,
           "tracking warnings must outrank the mixed near-completion hint");
    session.combat.incomingBolts = 1;
    expect(composeQuestHud(session, tracked(), false).lines[2].tone == QuestHudTone::Threat,
           "incoming threats must outrank the mixed near-completion hint");
    session.combat.incomingBolts = 0;
    session.basicTraining.available = session.basicTraining.meleeAvailable = true;
    expect(composeQuestHud(session, tracked(), false).lines[2].tone == QuestHudTone::ControlHint,
           "research exercises must suppress the mixed near-completion hint");
    session.basicTraining.available = session.basicTraining.meleeAvailable = false;
    expect(drill.targetHits == 2 && drill.defenses == 1,
           "near-completion guidance must not mutate curriculum progress");
    drill.targetHitGoal = drill.defenseGoal = 1;
    drill.targetHits = drill.defenses = 0;
    expect(std::strcmp(mixedDrillRemainingGoal(drill), "MIXED: REACH AND DEFEND") == 0,
           "single-credit objectives must not look nearly complete on entry");
    drill.targetHitGoal = drill.defenseGoal = std::numeric_limits<std::uint32_t>::max();
    drill.targetHits = drill.defenses = drill.targetHitGoal - 1;
    expect(std::strcmp(mixedDrillRemainingGoal(drill),
                       "MIXED: 1 CREDIT EACH - REACH/DEFEND") == 0,
           "maximum-size goals must calculate remaining credit safely");
    drill.targetHitGoal = 3;
    drill.defenseGoal = 2;
    drill.targetHits = 0;
    drill.defenses = 0;
    auto withoutLeft = tracked();
    withoutLeft.leftControllerTracked = 0;
    hud = composeQuestHud(session, withoutLeft, false);
    expect(hud.lineCount == 3 &&
           std::strcmp(hud.lines[2].text.data(), "MIXED: REACH AND DEFEND") == 0,
           "mixed guidance must allow saber defense without an off-hand controller");
    session.combat.incomingBolts = 1;
    expect(composeQuestHud(session, tracked(), false).lines[2].tone == QuestHudTone::Threat,
           "an incoming threat must outrank both-goals guidance");
    session.combat.incomingBolts = 0;
    session.basicTraining.available = session.basicTraining.meleeAvailable = true;
    expect(composeQuestHud(session, tracked(), false).lines[2].tone == QuestHudTone::ControlHint,
           "research exercises must suppress both-goals guidance");
    session.basicTraining.available = session.basicTraining.meleeAvailable = false;
    drill.targetHits = 3;
    drill.defenses = 2;
    expect(composeQuestHud(session, tracked(), false).lines[2].tone == QuestHudTone::ControlHint,
           "a completed mixed model must not advertise remaining work");
    drill.defenses = 0;
    drill.defenseGoal = 0;
    expect(composeQuestHud(session, tracked(), false).lines[2].tone == QuestHudTone::ControlHint,
           "invalid mixed goals must not advertise remaining work");
    drill.defenseGoal = 2;
    session.combat.incomingBolts = 1;
    expect(composeQuestHud(session, tracked(), false).lines[2].tone == QuestHudTone::Threat,
           "incoming combat must outrank remaining-goal guidance");
    session.combat.incomingBolts = 0;
    expect(composeQuestHud(session, tracked(), true).lines[2].tone == QuestHudTone::RecordingWarning,
           "recording failure must outrank remaining-goal guidance");
    auto untracked = tracked();
    untracked.headsetTracked = 0;
    expect(composeQuestHud(session, untracked, false).lines[2].tone == QuestHudTone::TrackingWarning,
           "tracking loss must outrank remaining-goal guidance");
    drill.phaseFlash01 = 1.0f;
    expect(std::strcmp(composeQuestHud(session, tracked(), false).lines[2].text.data(),
                       "MIXED PHASE") == 0,
           "phase transition feedback must outrank remaining-goal guidance");
    drill.phaseFlash01 = 0.0f;
    session.movementPrompt = MovementPromptId::ReachOverhead;
    expect(composeQuestHud(session, tracked(), false).lines[2].tone == QuestHudTone::MovementPrompt,
           "live movement coaching must outrank remaining-goal guidance");
    session.movementPrompt = MovementPromptId::None;
    session.basicTraining.available = session.basicTraining.meleeAvailable = true;
    expect(composeQuestHud(session, tracked(), false).lines[2].tone == QuestHudTone::ControlHint,
           "research exercises must not receive default mixed-drill guidance");
    session.basicTraining.available = session.basicTraining.meleeAvailable = false;
    session.basicPlayer.interactionPaused = true;
    expect(composeQuestHud(session, tracked(), false).lineCount == 2,
           "paused interaction must suppress remaining-goal guidance");
    expect(drill.targetHits == 3 && drill.defenses == 0 && drill.defenseGoal == 2,
           "HUD composition must not mutate curriculum state");
}

void checkFinalCreditGuidance() {
    auto session = basic();
    session.hud.health = session.hud.maxHealth = 100.0f;
    auto& drill = session.basicDrill;
    drill.phase = BasicDrillPhase::Reach;
    drill.targetHitGoal = 3;
    drill.targetHits = 2;
    drill.defenseGoal = 2;
    const auto tracking = tracked();
    const auto checkQuest = [&](const char* expected, QuestHudTone tone) {
        const auto hud = composeQuestHud(session, tracking, false);
        expect(hud.lineCount == 3 && hud.lines[2].tone == tone &&
                   std::strcmp(hud.lines[2].text.data(), expected) == 0,
               "final credit hint must use the existing quiet Quest status slot");
    };
    checkQuest("REACH: 1 CREDIT LEFT", QuestHudTone::ReachPhase);
    DojoHudCompositionInput desktop{
        .model = session.hud,
        .tracking = tracking,
        .framebufferExtent = {2560, 1440},
        .basicTraining = &session.basicTraining,
        .detail = DojoHudDetail::CompactPreview,
        .reachExploration = basicReachExploration(session),
        .basicFinalCreditHint = basicQuietFinalCreditHint(session),
        .basicDrill = &drill,
    };
    const auto desktopHas = [&](const char* text) {
        const auto layout = composeDojoHud(desktop).layout;
        for (std::size_t i = 0; i < layout.count; ++i)
            if (std::strcmp(layout.lines[i].text, text) == 0) return true;
        return false;
    };
    expect(desktopHas("REACH: 1 CREDIT LEFT"),
           "desktop must show the same reach credit hint");
    drill.phase = BasicDrillPhase::Defense;
    drill.defenses = 1;
    desktop.reachExploration = basicReachExploration(session);
    desktop.basicFinalCreditHint = basicQuietFinalCreditHint(session);
    checkQuest("DEFEND: 1 CREDIT LEFT", QuestHudTone::DefensePhase);
    expect(!desktop.reachExploration && desktopHas("DEFEND: 1 CREDIT LEFT"),
           "desktop defense hint must not require reach exploration");
    desktop.replayPresentation = true;
    expect(desktopHas("REPLAY DEFEND: 1 CREDIT LEFT"),
           "desktop replay must identify derived credit guidance");
    desktop.recordingFailed = true;
    expect(!desktopHas("REPLAY DEFEND: 1 CREDIT LEFT"),
           "recording failure must suppress optional desktop guidance");
    desktop.recordingFailed = false;

    session.combat.incomingBolts = 1;
    expect(!basicQuietFinalCreditHint(session) && status(session) == QuestHudTone::Threat,
           "incoming threat must suppress the credit hint");
    session.combat.incomingBolts = 0;
    expect(composeQuestHud(session, tracking, true).lines[2].tone == QuestHudTone::RecordingWarning,
           "recording failure must take priority over the credit hint");
    auto lost = tracking;
    lost.rightControllerTracked = 0;
    expect(composeQuestHud(session, lost, false).lines[2].tone == QuestHudTone::TrackingWarning,
           "tracking loss must take priority over the credit hint");
    drill.phaseFlash01 = 1.0f;
    expect(!basicQuietFinalCreditHint(session) &&
               composeQuestHud(session, tracking, false).lines[2].tone == QuestHudTone::DefensePhase,
           "phase transition must take priority over the credit hint");
    drill.phaseFlash01 = 0.0f;
    session.movementPrompt = MovementPromptId::OffHandPassive;
    expect(!basicQuietFinalCreditHint(session) &&
               composeQuestHud(session, tracking, false).lines[2].tone == QuestHudTone::MovementPrompt,
           "live coaching must take priority over the credit hint");
    session.movementPrompt = MovementPromptId::None;
    session.basicPlayer.interactionPaused = true;
    expect(!basicQuietFinalCreditHint(session), "paused play must suppress credit guidance");
    session.basicPlayer.interactionPaused = false;
    session.saberValid = false;
    expect(!basicQuietFinalCreditHint(session), "unavailable saber must suppress credit guidance");
    session.saberValid = true;
    session.basicTraining.available = session.basicTraining.meleeAvailable = true;
    expect(!basicQuietFinalCreditHint(session), "research exercise must keep its own guidance");
    session.basicTraining.available = session.basicTraining.meleeAvailable = false;
    drill.defenses = 2;
    expect(!basicDrillFinalCreditHint(drill), "completed goal must not advertise a credit left");
    drill.defenses = 0;
    drill.defenseGoal = 1;
    expect(!basicDrillFinalCreditHint(drill), "single-credit goal must not show an early hint");
    drill.defenseGoal = 0;
    expect(!basicDrillFinalCreditHint(drill), "zero goal must not underflow");
    drill.phase = BasicDrillPhase::Mixed;
    drill.defenseGoal = 2;
    drill.defenses = 1;
    expect(!basicDrillFinalCreditHint(drill), "Mixed must retain its distinct existing guidance");
    drill.phase = BasicDrillPhase::Reach;
    drill.targetHitGoal = std::numeric_limits<std::uint32_t>::max();
    drill.targetHits = drill.targetHitGoal - 1;
    expect(basicDrillFinalCreditHint(drill) != nullptr,
           "maximum bounded goal must admit exactly one credit remaining");
}

void checkMixedGuidanceAcrossPresentationSurfaces() {
    auto session = basic();
    session.hud.health = session.hud.maxHealth;
    auto& drill = session.basicDrill;
    drill.phase = BasicDrillPhase::Mixed;
    drill.targetHitGoal = drill.targetHits = 3;
    drill.defenseGoal = 2;
    drill.defenses = 1;
    const TrackingFrame tracking = tracked();
    ReachExplorationModel exploration;
    DojoHudCompositionInput desktop{
        .model = session.hud,
        .tracking = tracking,
        .framebufferExtent = {2560, 1440},
        .basicTraining = &session.basicTraining,
        .detail = DojoHudDetail::CompactPreview,
        .reachExploration = &exploration,
        .basicDrill = &drill,
    };
    const auto desktopHasHint = [&]() {
        const auto layout = composeDojoHud(desktop).layout;
        for (std::size_t i = 0; i < layout.count; ++i)
            if (std::strcmp(layout.lines[i].text, "MIXED: DEFEND - 1 CREDIT LEFT") == 0)
                return true;
        return false;
    };
    const auto questHasHint = [&]() {
        const auto hud = composeQuestHud(session, tracking, false);
        for (std::size_t i = 0; i < hud.lineCount; ++i)
            if (std::strcmp(hud.lines[i].text.data(), "MIXED: DEFEND - 1 CREDIT LEFT") == 0)
                return true;
        return false;
    };

    for (bool available : {false, true}) {
        for (bool meleeAvailable : {false, true}) {
            session.basicTraining.available = available;
            session.basicTraining.meleeAvailable = meleeAvailable;
            const bool expected = !(available && meleeAvailable);
            const bool allowed = mixedDrillGuidanceAllowed(session.basicTraining);
            expect(allowed == expected && desktopHasHint() == expected &&
                   questHasHint() == expected &&
                   basicDrillDefenseEmphasis(drill, allowed) == expected,
                   "Mixed admission must agree across target, desktop and Quest");

            const auto tint = practiceTargetPresentationTint(
                MovementPromptId::None, glm::vec4(1.0f), session.practiceRound,
                drill, false, allowed);
            const bool defenseTint = std::abs(tint.r - 0.58f) < 0.0001f &&
                std::abs(tint.g - 0.62f) < 0.0001f &&
                std::abs(tint.b - 0.66f) < 0.0001f;
            expect(defenseTint == expected,
                   "Mixed admission must control the target defense tint");

            drill.phase = BasicDrillPhase::Defense;
            expect(basicDrillDefenseEmphasis(drill, allowed),
                   "legacy Defense phase must survive research admission");
            drill.phase = BasicDrillPhase::Mixed;
            drill.available = false;
            expect(!basicDrillDefenseEmphasis(drill, allowed) &&
                   !desktopHasHint() && !questHasHint(),
                   "unavailable drill must not emit Mixed guidance");
            drill.available = true;

            const auto flashTint = practiceTargetPresentationTint(
                MovementPromptId::None, glm::vec4(1.0f), session.practiceRound,
                drill, true, allowed);
            expect(flashTint == glm::vec4(1.0f),
                   "flash without immediate coaching must suppress progress tint");
            session.movementPrompt = MovementPromptId::ReachOverhead;
            desktop.movementPrompt = session.movementPrompt;
            expect(!desktopHasHint() && !questHasHint(),
                   "immediate coaching must outrank Mixed HUD guidance");
            desktop.movementPrompt = session.movementPrompt = MovementPromptId::None;
            expect(drill.targetHits == 3 && drill.targetHitGoal == 3 &&
                   drill.defenses == 1 && drill.defenseGoal == 2 &&
                   session.basicTraining.available == available &&
                   session.basicTraining.meleeAvailable == meleeAvailable,
                   "presentation must not mutate training or drill inputs");
        }
    }
}

void checkMinimalHeadsetHud() {
    SessionReadView session;
    session.hud.health = 72.0f;
    session.hud.maxHealth = 100.0f;
    session.hud.energy = 31.0f;
    session.hud.maxEnergy = 100.0f;
    session.hud.score = 987;
    session.hud.combo = 12;
    session.basicDrill.available = true;
    session.flowProgress.available = true;
    std::snprintf(session.hud.levelLabel, sizeof(session.hud.levelLabel), "EXTRA INSTRUCTION");
    auto hud = composeQuestMinimalHud(session);
    expect(hud.lineCount == 2 && hud.lines[0].tone == QuestHudTone::Health &&
           hud.lines[1].tone == QuestHudTone::Energy &&
           std::strcmp(hud.lines[0].text.data(), "<HP> [#######---]  72") == 0 &&
           std::strcmp(hud.lines[1].text.data(), "<EN> [###-------]  31") == 0 &&
           hud.lines[0].y == 42.0f && hud.lines[1].y == 82.0f &&
           hud.lines[0].size == 30.0f && hud.lines[1].size == 30.0f,
           "normal headset HUD must show only the two colored health and energy bars");
    expect(questHudToneColor(hud.lines[0].tone) == hud::kHpColor &&
           questHudToneColor(hud.lines[1].tone) == hud::kEnergyColor,
           "headset bar colors must match the desktop HUD");
    session.hud.health = 20.0f;
    hud = composeQuestMinimalHud(session);
    expect(hud.lineCount == 2 && hud.lines[0].tone == QuestHudTone::StatsCritical &&
           std::strcmp(hud.lines[0].text.data(), "<HP> [##--------]  20") == 0 &&
           hud.lines[1].tone == QuestHudTone::Energy,
           "minimal HUD must preserve critical health coloring");
    session.hud.playerHitFlash01 = 1.0f;
    session.hud.energy = 0.0f;
    hud = composeQuestMinimalHud(session);
    expect(hud.lines[0].tone == QuestHudTone::StatsDamaged &&
           hud.lines[1].tone == QuestHudTone::EnergyEmpty &&
           std::strcmp(hud.lines[1].text.data(), "<EN> [----------]   0") == 0 &&
           questHudToneColor(hud.lines[1].tone) == hud::kEnergyEmptyColor,
           "hit feedback and empty energy coloring must remain independent");
    session.hud.playerHitFlash01 = 0.0f;
    session.hud.health = 150.0f;
    session.hud.energy = std::numeric_limits<float>::quiet_NaN();
    hud = composeQuestMinimalHud(session);
    expect(std::strcmp(hud.lines[0].text.data(), "<HP> [##########] 150") == 0 &&
           std::strstr(hud.lines[1].text.data(), "[??????????]") != nullptr,
           "bars must saturate finite values and mark unknown values");
}

void checkModeInstructionPreservesWarningSlot() {
    SessionReadView session;
    session.saberValid = true;
    session.hud.health = session.hud.maxHealth = 100.0f;
    session.hud.energy = session.hud.maxEnergy = 100.0f;
    std::snprintf(session.hud.levelLabel, sizeof(session.hud.levelLabel), "FLOW: HOLD BOTH 50%%");
    const auto recording = composeQuestHud(session, tracked(), true);
    expect(recording.lineCount == 3 && recording.lines[0].tone == QuestHudTone::Primary &&
           std::strcmp(recording.lines[0].text.data(), "FLOW: HOLD BOTH 50%") == 0 &&
           recording.lines[2].tone == QuestHudTone::RecordingWarning,
           "wellness instruction must keep the final recording-warning slot");
    auto missingHead = tracked();
    missingHead.headsetTracked = 0;
    const auto tracking = composeQuestHud(session, missingHead, false);
    expect(tracking.lineCount == 3 && tracking.lines[2].tone == QuestHudTone::TrackingWarning,
           "mode instruction must not hide missing-world tracking warnings");
    std::memset(session.hud.levelLabel, 'X', sizeof(session.hud.levelLabel));
    const auto bounded = composeQuestHud(session, tracked(), true);
    expect(bounded.lineCount == 3 &&
           std::strlen(bounded.lines[0].text.data()) == sizeof(session.hud.levelLabel) &&
           bounded.lines[2].tone == QuestHudTone::RecordingWarning,
           "mode labels must remain bounded even without a terminator");
}
} // namespace

int main() {
    checkOutputLayout();
    checkFontQuadBounds();
    checkCombatCueHighlight();
    checkDefaultBasicRegression();
    checkUntrackedLeftGuardGuidance();
    checkUnavailableSaberGuidance();
    checkThreatsAcrossResearchBlocks();
    checkResearchSpecificity();
    checkEnergyAndCriticalWarnings();
    checkNonurgentFeedbackSurvives();
    checkHoldProgressAlwaysBounded();
    checkMixedDrillRemainingGoal();
    checkFinalCreditGuidance();
    checkMixedGuidanceAcrossPresentationSurfaces();
    checkModeInstructionPreservesWarningSlot();
    checkMinimalHeadsetHud();
    if (!ok) return 1;
    std::puts("PASS: Quest HUD warning priority and guidance contracts");
}
