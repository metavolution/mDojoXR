#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <limits>

#include "gameplay/SimpleDojoMode.h"
#include "render/DojoHudComposition.h"

namespace {

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

constexpr float kFbW = 2560.0f;
constexpr float kFbH = 1440.0f;

const mdojo::HudLine* findLine(const mdojo::HudLayout& l, const char* prefix) {
    for (std::size_t i = 0; i < l.count; ++i) {
        if (std::strncmp(l.lines[i].text, prefix, std::strlen(prefix)) == 0) {
            return &l.lines[i];
        }
    }
    return nullptr;
}

bool checkMixedDrillDesktopGuidance() {
    mdojo::HudModel model;
    model.health = model.maxHealth = 100.0f;
    model.energy = model.maxEnergy = 100.0f;
    mdojo::TrackingFrame tracking;
    tracking.headsetTracked = tracking.leftControllerTracked = tracking.rightControllerTracked = 1;
    mdojo::ReachExplorationModel exploration;
    mdojo::BasicDrillModel drill;
    drill.available = true;
    drill.phase = mdojo::BasicDrillPhase::Mixed;
    drill.targetHitGoal = 3;
    drill.defenseGoal = 2;
    drill.targetHits = 3;
    drill.defenses = 1;
    mdojo::DojoHudCompositionInput input{
        .model = model,
        .tracking = tracking,
        .framebufferExtent = {static_cast<uint32_t>(kFbW), static_cast<uint32_t>(kFbH)},
        .detail = mdojo::DojoHudDetail::CompactPreview,
        .reachExploration = &exploration,
        .basicDrill = &drill,
    };
    auto layout = mdojo::composeDojoHud(input).layout;
    if (!findLine(layout, "MIXED: DEFEND - 1 CREDIT LEFT"))
        return fail("desktop must identify the last mixed defense credit");
    drill.defenses = 0;
    layout = mdojo::composeDojoHud(input).layout;
    if (!findLine(layout, "MIXED: TARGET GOAL MET - DEFEND"))
        return fail("desktop must retain the general mixed defense hint");
    drill.targetHits = 1;
    layout = mdojo::composeDojoHud(input).layout;
    if (!findLine(layout, "MIXED: REACH AND DEFEND"))
        return fail("desktop must identify both open mixed objectives");
    drill.targetHits = 2;
    drill.defenses = 1;
    layout = mdojo::composeDojoHud(input).layout;
    if (!findLine(layout, "MIXED: 1 CREDIT EACH - REACH/DEFEND"))
        return fail("desktop must identify the last credit in both mixed objectives");
    input.replayPresentation = true;
    layout = mdojo::composeDojoHud(input).layout;
    if (!findLine(layout, "REPLAY MIXED: 1 CREDIT EACH - REACH/DEFEND"))
        return fail("desktop replay must label both remaining mixed credits");
    drill.targetHits = 2;
    drill.defenses = 2;
    input.replayPresentation = true;
    layout = mdojo::composeDojoHud(input).layout;
    if (!findLine(layout, "REPLAY MIXED: REACH - 1 CREDIT LEFT"))
        return fail("desktop replay must label the last mixed reach credit");
    drill.targetHits = 1;
    drill.defenses = 2;
    layout = mdojo::composeDojoHud(input).layout;
    if (!findLine(layout, "REPLAY MIXED: DEFENSE GOAL MET - REACH"))
        return fail("desktop replay must label its remaining mixed reach guidance");
    input.recordingFailed = true;
    layout = mdojo::composeDojoHud(input).layout;
    if (findLine(layout, "REPLAY MIXED:"))
        return fail("recording failure must suppress optional mixed guidance");
    input.recordingFailed = false;
    input.reachExploration = nullptr;
    layout = mdojo::composeDojoHud(input).layout;
    if (findLine(layout, "REPLAY MIXED:"))
        return fail("absence of quiet Basic admission must suppress mixed guidance");
    input.reachExploration = &exploration;
    mdojo::BasicTrainingModel training;
    training.available = training.meleeAvailable = true;
    input.basicTraining = &training;
    layout = mdojo::composeDojoHud(input).layout;
    if (findLine(layout, "REPLAY MIXED:"))
        return fail("research exercises must suppress default mixed guidance");
    if (drill.targetHits != 1 || drill.defenses != 2)
        return fail("desktop guidance must not mutate drill progress");
    return true;
}

bool checkBarBuilder() {
    char bar[mdojo::hud::kBarSlots + 4];

    mdojo::hud::barInto(bar, sizeof(bar), 1.0f);
    if (std::strcmp(bar, "[##########]") != 0) return fail("full bar mismatch");

    mdojo::hud::barInto(bar, sizeof(bar), 0.5f);
    if (std::strcmp(bar, "[#####-----]") != 0) return fail("half bar mismatch");

    mdojo::hud::barInto(bar, sizeof(bar), 0.0f);
    if (std::strcmp(bar, "[----------]") != 0) return fail("empty bar mismatch");

    mdojo::hud::barInto(bar, sizeof(bar), 7.5f);   // clamps
    if (std::strcmp(bar, "[##########]") != 0) return fail("overfull bar did not clamp");
    for (const float value : {std::numeric_limits<float>::quiet_NaN(),
                              std::numeric_limits<float>::infinity(),
                              -std::numeric_limits<float>::infinity()}) {
        mdojo::hud::barInto(bar, sizeof(bar), value);
        if (std::strcmp(bar, "[??????????]") != 0)
            return fail("non-finite bar must be marked unknown");
    }
    mdojo::hud::barInto(nullptr, 0, 0.5f);
    mdojo::hud::barInto(nullptr, sizeof(bar), 0.5f);
    char bounded[] = {'X', 'Y', 'Z'};
    mdojo::hud::barInto(bounded, 0, 0.5f);
    if (bounded[0] != 'X' || bounded[1] != 'Y' || bounded[2] != 'Z')
        return fail("zero-capacity bar must not write");
    mdojo::hud::barInto(bounded, 2, 0.5f);
    if (bounded[0] != '[' || bounded[1] != '\0' || bounded[2] != 'Z')
        return fail("short bar must terminate within its capacity");
    mdojo::HudModel invalid;
    invalid.maxHealth = invalid.maxEnergy = 100.0f;
    invalid.health = std::numeric_limits<float>::quiet_NaN();
    invalid.energy = std::numeric_limits<float>::infinity();
    const auto layout = mdojo::buildDojoHud(invalid, kFbW, kFbH);
    const auto* health = findLine(layout, "<HP>");
    const auto* energy = findLine(layout, "<EN>");
    if (!health || !energy || !std::strstr(health->text, "[??????????]") ||
        !std::strstr(energy->text, "[??????????]"))
        return fail("non-finite health and energy must remain visibly unknown in the HUD");
    return true;
}

bool checkBarFractionLayout() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float largest = std::numeric_limits<float>::max();
    const float smallestNormal = std::numeric_limits<float>::min();
    struct Case {
        const char* name;
        float value;
        float maximum;
        float expectedFraction;
        const char* expectedBar;
    };
    const Case cases[] = {
        {"NaN value", nan, 100.0f, nan, "[??????????]"},
        {"positive infinite value", inf, 100.0f, nan, "[??????????]"},
        {"negative infinite value", -inf, 100.0f, nan, "[??????????]"},
        {"NaN maximum", 50.0f, nan, nan, "[??????????]"},
        {"positive infinite maximum", 50.0f, inf, nan, "[??????????]"},
        {"negative infinite maximum", 50.0f, -inf, nan, "[??????????]"},
        {"invalid value before zero fallback", nan, 0.0f, nan, "[??????????]"},
        {"zero maximum", 50.0f, 0.0f, 0.0f, "[----------]"},
        {"negative maximum", 50.0f, -1.0f, 0.0f, "[----------]"},
        {"positive overflow", largest, smallestNormal, 1.0f, "[##########]"},
        {"negative overflow", -largest, smallestNormal, 0.0f, "[----------]"},
        {"ordinary half", 50.0f, 100.0f, 0.5f, "[#####-----]"},
        {"below first rounding boundary", 0.049f, 1.0f, 0.049f, "[----------]"},
        {"above first rounding boundary", 0.051f, 1.0f, 0.051f, "[#---------]"},
        {"below middle rounding boundary", 0.449f, 1.0f, 0.449f, "[####------]"},
        {"above middle rounding boundary", 0.451f, 1.0f, 0.451f, "[#####-----]"},
    };

    for (const auto& test : cases) {
        const float fraction = mdojo::hud::barFraction(test.value, test.maximum);
        if (std::isnan(test.expectedFraction) ? !std::isnan(fraction)
                                              : fraction != test.expectedFraction) {
            std::fprintf(stderr, "FAIL: bar fraction: %s\n", test.name);
            return false;
        }
        // Exercise the two model fields independently so neither can mask the other.
        for (const bool healthUnderTest : {true, false}) {
            mdojo::HudModel model;
            model.health = model.energy = 50.0f;
            model.maxHealth = model.maxEnergy = 100.0f;
            if (healthUnderTest) {
                model.health = test.value;
                model.maxHealth = test.maximum;
            } else {
                model.energy = test.value;
                model.maxEnergy = test.maximum;
            }
            const auto layout = mdojo::buildDojoHud(model, kFbW, kFbH);
            const auto* changed = findLine(layout, healthUnderTest ? "<HP>" : "<EN>");
            const auto* unchanged = findLine(layout, healthUnderTest ? "<EN>" : "<HP>");
            if (!changed || !unchanged || !std::strstr(changed->text, test.expectedBar) ||
                !std::strstr(unchanged->text, "[#####-----]")) {
                std::fprintf(stderr, "FAIL: %s HUD bar: %s\n",
                             healthUnderTest ? "health" : "energy", test.name);
                return false;
            }
        }
    }
    return true;
}

bool checkFreshGameLayout() {
    mdojo::SimpleDojoMode game;
    const mdojo::HudLayout l = buildDojoHud(game.hud(), kFbW, kFbH);

    const mdojo::HudLine* hp = findLine(l, "<HP>");
    if (!hp) return fail("no HP line");
    if (!std::strstr(hp->text, "[##########]") || !std::strstr(hp->text, "100")) {
        return fail("fresh HP line should be full");
    }
    if (hp->anchorPx.x != mdojo::hud::kMarginPx) return fail("HP not top-left anchored");

    const mdojo::HudLine* en = findLine(l, "<EN>");
    if (!en) return fail("no EN line");
    if (!std::strstr(en->text, "[##########]")) return fail("fresh EN line should be full");

    const mdojo::HudLine* score = findLine(l, "SCORE");
    if (!score) return fail("no score line");
    const float centreOffset =
        score->anchorPx.x +
        mdojo::hud::textWidthPx(score->text, score->pxSize) * 0.5f - kFbW * 0.5f;
    if (centreOffset < -1.0f || centreOffset > 1.0f) return fail("score not centred");

    if (findLine(l, "COMBO")) return fail("combo shown with no combo running");
    if (findLine(l, "!!")) return fail("critical banner shown at full health");

    const mdojo::HudLine* stats = findLine(l, "DEFLECT");
    if (!stats) return fail("no stats line");
    const float right = stats->anchorPx.x +
                        mdojo::hud::textWidthPx(stats->text, stats->pxSize);
    if (right > kFbW - mdojo::hud::kMarginPx + 1.0f) return fail("stats overflow right edge");
    if (std::strstr(stats->text, "BLOCK")) {
        return fail("BLOCK should not appear before the off-hand guard has ever fired");
    }
    return true;
}

bool checkOffHandBlockStatAppearsWhenUsed() {
    mdojo::SimpleDojoMode game;
    // Saber untracked (isolates the guard from blade deflection); left hand
    // raised near chest height, where marksman bolts are aimed.
    mdojo::TrackingFrame f;
    f.headsetTracked = 1;
    f.headsetPose.position[1] = 1.70f;
    f.rightControllerTracked = 1;  // Basic pauses threats while the saber hand is lost; keep it tracked but away from the bolt path
    f.rightControllerPose.orientation[3] = 1.0f;
    f.leftControllerTracked = 1;
    f.leftControllerPose.position[1] = 1.35f;  // chest height: 1.70 - kChestDrop(0.35)
    f.leftControllerPose.orientation[3] = 1.0f;

    double t = 0.0;
    for (int i = 0; i < 60 * 8 && game.arena().offHandBlocks() == 0; ++i) {
        t += 1.0 / 60.0;
        game.update(t, 1.0f / 60.0f, 1.0f / 60.0f, f);
    }
    if (game.arena().offHandBlocks() == 0) return fail("guard never blocked a bolt to exercise the stat");

    const mdojo::HudLayout l = buildDojoHud(game.hud(), kFbW, kFbH);
    const mdojo::HudLine* stats = findLine(l, "DEFLECT");
    if (!stats) return fail("no stats line once the guard has blocked");
    if (!std::strstr(stats->text, "BLOCK")) return fail("BLOCK missing once offHandBlocks > 0");
    return true;
}

bool checkSymmetryFocusRewardsOnlyVerifiedOffHandBlocks() {
    mdojo::SimpleDojoMode neutral;
    mdojo::SimpleDojoMode focused;
    // Deliberately over-range: GameSystem must normalise the public tuning
    // seam, so a block still earns at most the one authored bonus point.
    focused.setSessionTuning(mdojo::SessionTuning{.symmetryEmphasis = 2.0f});

    mdojo::TrackingFrame f;
    f.headsetTracked = 1;
    f.headsetPose.position[1] = 1.70f;
    f.rightControllerTracked = 1;  // Basic pauses threats while the saber hand is lost; keep it tracked but away from the bolt path
    f.rightControllerPose.orientation[3] = 1.0f;
    f.leftControllerTracked = 1;
    f.leftControllerPose.position[1] = 1.35f;
    f.leftControllerPose.orientation[3] = 1.0f;

    double t = 0.0;
    for (int i = 0; i < 60 * 8 && focused.arena().offHandBlocks() == 0; ++i) {
        t += 1.0 / 60.0;
        neutral.update(t, 1.0f / 60.0f, 1.0f / 60.0f, f);
        focused.update(t, 1.0f / 60.0f, 1.0f / 60.0f, f);
    }
    if (focused.arena().offHandBlocks() == 0 ||
        focused.arena().offHandBlocks() != neutral.arena().offHandBlocks()) {
        return fail("symmetry fixture did not produce matching verified off-hand blocks");
    }
    if (neutral.score() != 0) return fail("neutral off-hand blocks changed authored score behavior");
    if (focused.score() != focused.arena().offHandBlocks()) {
        return fail("symmetry block bonus was not bounded to one point per block");
    }

    f.headsetTracked = 0;
    if (mdojo::offHandEngaged(f)) {
        return fail("off-hand engagement accepted a pose without tracked head truth");
    }
    return true;
}

bool checkDamagedGameLayout() {
    mdojo::SimpleDojoMode game;

    // Drive real gameplay to a damaged state: untracked saber, let drone
    // bolts land until integrity is depleted.
    mdojo::TrackingFrame f;
    f.headsetTracked = 1;
    f.headsetPose.position[1] = 1.70f;
    f.rightControllerTracked = 1;  // Basic pauses threats while the saber hand is lost; keep it tracked but away from the bolt path
    f.rightControllerPose.orientation[3] = 1.0f;

    double t = 0.0;
    for (int i = 0; i < 60 * 60 && game.health() > 0.0f; ++i) {  // up to 60 s
        t += 1.0 / 60.0;
        game.update(t, 1.0f / 60.0f, 1.0f / 60.0f, f);
    }
    if (game.health() > 0.0f) return fail("bolts never depleted integrity");

    const mdojo::HudLayout l = buildDojoHud(game.hud(), kFbW, kFbH);
    const mdojo::HudLine* hp = findLine(l, "<HP>");
    if (!hp || !std::strstr(hp->text, "[----------]")) {
        return fail("depleted HP bar should be empty");
    }
    if (!findLine(l, "!!")) return fail("no critical banner at zero health");
    return true;
}

bool checkEnergyDrainReflected() {
    mdojo::SimpleDojoMode game;
    mdojo::TrackingFrame f;
    f.headsetTracked = 1;
    f.headsetPose.position[1] = 1.70f;
    f.rightControllerTracked = 1;
    f.rightControllerPose.position[1] = 1.35f;
    f.rightController.grip = 1.0f;     // guard held
    f.rightController.trigger = 1.0f;  // and exerting

    double t = 0.0;
    for (int i = 0; i < 60; ++i) {  // 1 s at 33/s drain
        t += 1.0 / 60.0;
        game.update(t, 1.0f / 60.0f, 1.0f / 60.0f, f);
    }
    if (game.energy() >= mdojo::SimpleDojoMode::kMaxEnergy - 20.0f) {
        return fail("guard+exert did not drain energy");
    }

    f.rightController.grip = 0.0f;
    f.rightController.trigger = 0.0f;
    const float drained = game.energy();
    for (int i = 0; i < 60; ++i) {
        t += 1.0 / 60.0;
        game.update(t, 1.0f / 60.0f, 1.0f / 60.0f, f);
    }
    if (game.energy() <= drained) return fail("energy did not regenerate at rest");
    return true;
}

bool checkTrainingFocusBannerIsBoundedAndReplayHonest() {
    mdojo::SimpleDojoMode game;
    mdojo::HudLayout live = buildDojoHud(game.hud(), kFbW, kFbH);
    mdojo::appendTrainingFocusBanner(live, "FOCUS: REACH", false, false, kFbW);
    const mdojo::HudLine* liveLine = findLine(live, "FOCUS: REACH");
    if (!liveLine) return fail("live training focus banner was not added");
    if (live.count > mdojo::HudLayout::kMaxLines) return fail("focus banner exceeded HUD capacity");

    mdojo::HudLayout replay = buildDojoHud(game.hud(), kFbW, kFbH);
    mdojo::appendTrainingFocusBanner(replay, "FOCUS: REACH", true, false, kFbW);
    const mdojo::HudLine* replayLine = findLine(replay, "REVIEW: FOCUS: REACH");
    if (!replayLine) return fail("replay focus banner did not disclose review-only state");
    if (std::strlen(replayLine->text) >= sizeof(replayLine->text)) {
        return fail("replay focus banner overflowed its fixed text buffer");
    }
    return true;
}

bool checkAppOwnedHudLineFailsClosedWhenUnavailable() {
    mdojo::HudLayout layout;
    if (mdojo::appendCenteredHudLine(layout, "", kFbW, 100.0f, mdojo::hud::kFocusColor)) {
        return fail("empty app-owned HUD text should be ignored");
    }
    for (std::size_t i = 0; i < mdojo::HudLayout::kMaxNormalLines; ++i) {
        if (!layout.add()) return fail("could not fill HUD layout fixture");
    }
    if (mdojo::appendCenteredHudLine(layout, "EXTRA", kFbW, 100.0f,
                                     mdojo::hud::kFocusColor)) {
        return fail("a full normal HUD budget should reject extra context");
    }
    return true;
}

bool checkTrainingFocusBannerAcceptsAbsentOptionalText() {
    mdojo::HudLayout layout;
    mdojo::appendTrainingFocusBanner(layout, nullptr, false, false, kFbW);
    if (layout.count != 0) return fail("absent optional training focus text changed the HUD");
    return true;
}

// The adaptive focus suffix makes the top-right counter line dynamic. Its
// fixed text buffer is already bounded; this check pins the complementary
// resize invariant: an intentionally maximal line must shrink rather than
// wander beyond a narrow desktop preview's safe margins.
bool checkFocusBonusStatsFitNarrowPreview() {
    mdojo::HudModel model;
    model.deflections = UINT32_MAX;
    model.hitsTaken = UINT32_MAX;
    model.offHandBlocks = UINT32_MAX;
    model.focusBonusPoints = UINT32_MAX;

    constexpr float kNarrowWidth = 960.0f;
    const mdojo::HudLayout layout = buildDojoHud(model, kNarrowWidth, 540.0f);
    const mdojo::HudLine* stats = findLine(layout, "DEFLECT");
    if (!stats || !std::strstr(stats->text, "F+")) {
        return fail("focus-attribution stats line was not emitted");
    }
    const float right = stats->anchorPx.x +
                        mdojo::hud::textWidthPx(stats->text, stats->pxSize);
    if (stats->pxSize <= 0.0f || stats->anchorPx.x < mdojo::hud::kMarginPx - 0.01f ||
        right > kNarrowWidth - mdojo::hud::kMarginPx + 0.01f) {
        return fail("focus-attribution stats overflowed the narrow preview lane");
    }

    const mdojo::HudLayout tooNarrow = buildDojoHud(model, 40.0f, 540.0f);
    if (findLine(tooNarrow, "DEFLECT") != nullptr) {
        return fail("stats line did not fail closed when its horizontal lane was absent");
    }
    return true;
}

bool checkTrackingStatusShowsProvenanceAndValidity() {
    mdojo::TrackingFrame frame;
    frame.headsetTracked = 1;
    frame.leftControllerTracked = 0;
    frame.rightControllerTracked = 1;

    mdojo::HudLayout desktop;
    frame.sourceKind = static_cast<uint8_t>(mdojo::TrackingSourceKind::Desktop);
    mdojo::appendTrackingStatus(desktop, frame, mdojo::trackingHudSourceForFrame(frame, false), kFbW, kFbH);
    const mdojo::HudLine* desktopLine = findLine(desktop, "TRACK DESKTOP");
    if (!desktopLine || !std::strstr(desktopLine->text, "OFFHAND UNTRACKED") ||
        !std::strstr(desktopLine->text, "H+ L- R+")) {
        return fail("desktop tracking status did not preserve frame validity");
    }
    if (desktopLine->color != mdojo::hud::kTrackingCautionColor) {
        return fail("off-hand tracking loss did not use the caution color");
    }
    if (desktopLine->anchorPx.y >= kFbH - mdojo::hud::kBottomMarginPx) {
        return fail("tracking status overlapped the movement-prompt baseline");
    }

    // Recorder degradation must be visible without rewriting canonical frame
    // validity or spending another bounded HUD line. The app keeps running in
    // best-effort mode, so this is an independent, high-severity provenance
    // signal rather than a fabricated tracking-loss state.
    frame.leftControllerTracked = 1;
    mdojo::HudLayout recordingFailed;
    mdojo::appendTrackingStatus(recordingFailed, frame,
                                mdojo::trackingHudSourceForFrame(frame, false),
                                kFbW, kFbH, true);
    const mdojo::HudLine* recordingFailedLine = findLine(recordingFailed, "TRACK DESKTOP");
    if (!recordingFailedLine || !std::strstr(recordingFailedLine->text, "REC FAILED") ||
        !std::strstr(recordingFailedLine->text, "H+ L+ R+") ||
        recordingFailedLine->color != mdojo::hud::kTrackingLostColor) {
        return fail("recorder failure was not explicit independent tracking provenance");
    }

    mdojo::HudLayout replay;
    mdojo::appendTrackingStatus(replay, frame, mdojo::trackingHudSourceForFrame(frame, true), kFbW, kFbH);
    if (!findLine(replay, "TRACK REPLAY")) {
        return fail("replay tracking status did not disclose replay provenance");
    }

    mdojo::HudLayout guardDrill;
    frame.sourceKind = static_cast<uint8_t>(mdojo::TrackingSourceKind::MockGuardDrill);
    mdojo::appendTrackingStatus(guardDrill, frame, mdojo::trackingHudSourceForFrame(frame, false), kFbW, kFbH);
    if (!findLine(guardDrill, "TRACK MOCK GUARD")) {
        return fail("guard-drill tracking status did not consume frame provenance");
    }

    mdojo::HudLayout saberLost;
    frame.sourceKind = static_cast<uint8_t>(mdojo::TrackingSourceKind::LiveXR);
    frame.headsetTracked = 1;
    frame.leftControllerTracked = 1;
    frame.rightControllerTracked = 0;
    mdojo::appendTrackingStatus(saberLost, frame,
                                mdojo::trackingHudSourceForFrame(frame, false), kFbW, kFbH);
    const mdojo::HudLine* saberLostLine = findLine(saberLost, "TRACK LIVE XR");
    if (!saberLostLine || !std::strstr(saberLostLine->text, "SABER LOST") ||
        saberLostLine->color != mdojo::hud::kTrackingLostColor) {
        return fail("saber tracking loss was not explicit and high-severity");
    }

    frame.headsetTracked = 0;
    const auto combined = mdojo::trackingHudHealthForFrame(frame);
    if (combined != mdojo::TrackingHudHealth::HeadAndSaberUntracked ||
        std::strcmp(mdojo::trackingHudHealthName(combined), "HEAD+SABER LOST") != 0) {
        return fail("combined head and saber tracking loss classification mismatch");
    }
    return true;
}

bool checkHeadLossExplainsWorldRulePause() {
    mdojo::TrackingFrame lostHead;
    lostHead.headsetTracked = 0;
    lostHead.leftControllerTracked = 1;
    lostHead.rightControllerTracked = 1;

    mdojo::HudLayout paused;
    mdojo::appendWorldInteractionPause(paused, lostHead, kFbW, kFbH);
    const mdojo::HudLine* pauseLine = findLine(paused, "HEAD LOST - WORLD RULES PAUSED");
    if (!pauseLine || pauseLine->color != mdojo::hud::kTrackingLostColor ||
        pauseLine->anchorPx.y != kFbH * 0.5f) {
        return fail("head-loss HUD cue did not state the world-rule pause clearly");
    }

    mdojo::HudLayout tracked;
    lostHead.headsetTracked = 1;
    mdojo::appendWorldInteractionPause(tracked, lostHead, kFbW, kFbH);
    if (tracked.count != 0) {
        return fail("world-rule pause cue appeared while the headset was tracked");
    }
    return true;
}

bool checkPresentationRecoveryIsExplicitAndTransient() {
    mdojo::HudLayout recovered;
    mdojo::appendPresentationRecoveryBanner(recovered, true, kFbW, kFbH);
    const mdojo::HudLine* line = findLine(recovered, "PRESENTATION TARGETS REBUILT");
    if (!line || line->color != mdojo::hud::kPresentationRecoveryColor ||
        line->anchorPx.y != kFbH * 0.58f) {
        return fail("presentation recovery banner was not explicit");
    }

    mdojo::HudLayout normal;
    mdojo::appendPresentationRecoveryBanner(normal, false, kFbW, kFbH);
    if (normal.count != 0) {
        return fail("presentation recovery banner persisted without a recovery event");
    }
    return true;
}

bool checkTrackingRecoveryIsExplicitAndTransient() {
    mdojo::HudLayout recovered;
    mdojo::appendTrackingRecoveryBanner(recovered, true, kFbW, kFbH);
    const mdojo::HudLine* line = findLine(recovered, "TRACKING RESTORED - RESUME TRAINING");
    if (!line || line->color != mdojo::hud::kTrackingRecoveredColor ||
        line->anchorPx.y != kFbH * 0.52f) {
        return fail("tracking recovery banner was not explicit");
    }

    mdojo::HudLayout normal;
    mdojo::appendTrackingRecoveryBanner(normal, false, kFbW, kFbH);
    if (normal.count != 0) return fail("tracking recovery banner persisted without recovery");
    return true;
}

bool checkSceneAssetStatusIsExplicitAndClassified() {
    mdojo::HudLayout adopted;
    mdojo::appendSceneAssetStatus(adopted, "SCENE ROOM:GLTF SABER:GLTF", false, kFbW);
    const mdojo::HudLine* adoptedLine = findLine(adopted, "SCENE ROOM:GLTF");
    if (!adoptedLine || adoptedLine->color != mdojo::hud::kSceneAssetReadyColor) {
        return fail("adopted scene status did not use ready provenance color");
    }

    mdojo::HudLayout fallback;
    mdojo::appendSceneAssetStatus(fallback, "SCENE ROOM:MISSING SABER:INVALID", true, kFbW);
    const mdojo::HudLine* fallbackLine = findLine(fallback, "SCENE ROOM:MISSING");
    if (!fallbackLine || fallbackLine->color != mdojo::hud::kSceneAssetFallbackColor) {
        return fail("fallback scene status did not use caution provenance color");
    }
    return true;
}

bool checkAmbientProbeStatusIsExplicitAndStableSilent() {
    mdojo::HudLayout stable;
    mdojo::appendMeshAmbientProbeStatus(stable, "stable", kFbW);
    if (stable.count != 0) return fail("stable ambient path consumed HUD space");

    mdojo::HudLayout probe;
    mdojo::appendMeshAmbientProbeStatus(probe, "env", kFbW);
    const mdojo::HudLine* line = findLine(probe, "AMBIENT PROBE: env");
    if (!line || line->color != mdojo::hud::kFocusColor) {
        return fail("ambient probe status was not explicit diagnostic provenance");
    }
    return true;
}

bool checkTrackingSourceContinuityIsVisibleOnlyWhenMixed() {
    mdojo::HudLayout singleSource;
    mdojo::appendTrackingSourceContinuity(singleSource, 0, kFbW, kFbH);
    if (singleSource.count != 0) return fail("single-source run consumed continuity HUD space");

    mdojo::HudLayout mixed;
    mdojo::appendTrackingSourceContinuity(mixed, 2, kFbW, kFbH);
    const mdojo::HudLine* line = findLine(mixed, "SOURCE CHANGES: 2");
    if (!line || line->color != mdojo::hud::kTrackingCautionColor) {
        return fail("mixed-source continuity was not visible as tracking caution");
    }
    return true;
}

bool checkReachMapCalibrationIsBoundedAndTransient() {
    mdojo::HudLayout cold;
    mdojo::appendReachMapCalibration(cold, false, 0.5f, kFbW, kFbH);
    if (cold.count != 0) return fail("invalid reach hint produced calibration provenance");

    mdojo::HudLayout warming;
    mdojo::appendReachMapCalibration(warming, true, 0.375f, kFbW, kFbH);
    const mdojo::HudLine* line = findLine(warming, "REACH MAP: CALIBRATING 38%");
    if (!line || line->color != mdojo::hud::kFocusColor ||
        line->anchorPx.y != kFbH * 0.34f) {
        return fail("reach-map warmup was not explicit presentation provenance");
    }

    mdojo::HudLayout ready;
    mdojo::appendReachMapCalibration(ready, true, 1.0f, kFbW, kFbH);
    if (ready.count != 0) return fail("fully calibrated reach map consumed HUD space");
    return true;
}

bool checkReachFocusGuidanceIsCalibratedAndTrackingSafe() {
    mdojo::ReachFocusHint hint;
    hint.valid = true;
    hint.confidence = 1.0f;
    hint.sector = 7;  // front-left
    hint.band = 2;    // high

    mdojo::TrackingFrame tracked;
    tracked.headsetTracked = 1;
    tracked.rightControllerTracked = 1;
    mdojo::HudLayout ready;
    mdojo::appendReachFocusGuidance(ready, hint, mdojo::MovementPromptId::None,
                                    tracked, kFbW, kFbH);
    const mdojo::HudLine* line = findLine(ready, "REACH FOCUS: FRONT-LEFT HIGH");
    if (!line || line->color != mdojo::hud::kFocusColor || line->anchorPx.y != kFbH * 0.34f) {
        return fail("calibrated reach focus did not produce an actionable HUD cue");
    }

    mdojo::HudLayout prompted;
    mdojo::appendReachFocusGuidance(prompted, hint, mdojo::MovementPromptId::ReachLow,
                                    tracked, kFbW, kFbH);
    if (prompted.count != 0) return fail("immediate movement prompt did not suppress reach focus");

    tracked.rightControllerTracked = 0;
    mdojo::HudLayout untracked;
    mdojo::appendReachFocusGuidance(untracked, hint, mdojo::MovementPromptId::None,
                                    tracked, kFbW, kFbH);
    if (untracked.count != 0) return fail("untracked saber produced stale reach focus guidance");
    return true;
}

bool checkNoticeCapacityIsReservedFromNormalContext() {
    if (mdojo::HudLayout::kMaxLines != 18 ||
        mdojo::HudLayout::kReservedNoticeLines != 3 ||
        mdojo::HudLayout::kMaxNormalLines + mdojo::HudLayout::kReservedNoticeLines !=
            mdojo::HudLayout::kMaxLines) {
        return fail("HUD capacity partition no longer matches notice policy");
    }

    mdojo::HudLayout layout;
    for (std::size_t i = 0; i < mdojo::HudLayout::kMaxNormalLines; ++i) {
        if (!layout.add()) return fail("could not fill normal HUD capacity");
    }
    if (layout.add() != nullptr) return fail("normal context entered a reserved notice slot");

    if (!mdojo::appendTrackingTransitionBanner(layout, true, kFbW, kFbH) ||
        !mdojo::appendTrackingRecoveryBanner(layout, true, kFbW, kFbH) ||
        !mdojo::appendPresentationRecoveryBanner(layout, true, kFbW, kFbH) ||
        layout.count != mdojo::HudLayout::kMaxLines) {
        return fail("recovery notices did not retain all reserved HUD slots");
    }
    if (mdojo::appendTrackingTransitionBanner(layout, true, kFbW, kFbH)) {
        return fail("full notice capacity accepted a fourth notice");
    }
    return true;
}

bool checkReachFocusGuidanceUsesBoundedNormalCapacity() {
    mdojo::HudLayout layout;
    for (std::size_t i = 0; i + 1 < mdojo::HudLayout::kMaxNormalLines; ++i) {
        if (!layout.add()) return fail("could not leave one normal slot for reach focus");
    }

    mdojo::ReachFocusHint hint;
    hint.valid = true;
    hint.confidence = 1.0f;
    hint.sector = 0;
    hint.band = 1;
    mdojo::TrackingFrame tracked;
    tracked.headsetTracked = 1;
    tracked.rightControllerTracked = 1;
    mdojo::appendReachFocusGuidance(layout, hint, mdojo::MovementPromptId::None,
                                    tracked, kFbW, kFbH);
    if (layout.count != mdojo::HudLayout::kMaxNormalLines ||
        !findLine(layout, "REACH FOCUS: FRONT MID")) {
        return fail("reach-focus guidance did not use its final normal HUD slot");
    }
    if (mdojo::appendCenteredHudLine(layout, "EXTRA", kFbW, 100.0f,
                                     mdojo::hud::kFocusColor)) {
        return fail("normal HUD capacity must remain fixed and fail closed");
    }
    return true;
}

bool checkGuidedReachCalibrationIsActionableInCompactPreview() {
    mdojo::HudLayout layout;
    mdojo::GuidedReachCalibrationState state;
    state.phase = mdojo::GuidedReachCalibrationPhase::Armed;
    mdojo::appendGuidedReachCalibration(layout, state, kFbW, kFbH);
    if (!findLine(layout, "REACH CAL: HOLD B AT COMFORTABLE FULL REACH")) {
        return fail("armed guided reach calibration was not visible");
    }

    layout = {};
    state.phase = mdojo::GuidedReachCalibrationPhase::Sampling;
    state.minimumHoldProgress = 0.72f;
    state.candidateReferenceM = 0.73f;
    state.stableSoFar = true;
    mdojo::appendGuidedReachCalibration(layout, state, kFbW, kFbH);
    if (!findLine(layout, "REACH CAL: HOLD STEADY 72%  0.73m")) {
        return fail("sampling calibration did not expose bounded progress/reference");
    }

    layout = {};
    state.stableSoFar = false;
    mdojo::appendGuidedReachCalibration(layout, state, kFbW, kFbH);
    if (!findLine(layout, "REACH CAL: TOO MUCH MOTION - RELEASE TO RETRY")) {
        return fail("unstable sampling did not expose actionable retry guidance");
    }

    layout = {};
    state.phase = mdojo::GuidedReachCalibrationPhase::Rejected;
    state.rejection = mdojo::GuidedReachCalibrationRejection::HoldTooShort;
    mdojo::appendGuidedReachCalibration(layout, state, kFbW, kFbH);
    if (!findLine(layout, "REACH CAL: HOLD LONGER - RETRY")) {
        return fail("typed calibration rejection was not explained in HUD");
    }

    layout = {};
    state.phase = mdojo::GuidedReachCalibrationPhase::Committed;
    state.lastCommittedReferenceM = 0.73f;
    mdojo::appendGuidedReachCalibration(layout, state, kFbW, kFbH);
    if (!findLine(layout, "REACH CAL: SAVED 0.73m - HOLD B TO RETAKE")) {
        return fail("committed calibration did not expose the accepted reference");
    }

    mdojo::HudModel model;
    mdojo::TrackingFrame tracking;
    tracking.headsetTracked = 1;
    tracking.leftControllerTracked = 1;
    tracking.rightControllerTracked = 1;
    tracking.sourceKind = static_cast<uint8_t>(mdojo::TrackingSourceKind::LiveXR);
    state.phase = mdojo::GuidedReachCalibrationPhase::Armed;
    const auto compact = mdojo::composeDojoHud({
        .model = model,
        .tracking = tracking,
        .framebufferExtent = {static_cast<uint32_t>(kFbW), static_cast<uint32_t>(kFbH)},
        .guidedReachCalibration = state,
        .detail = mdojo::DojoHudDetail::CompactPreview,
    });
    if (!findLine(compact.layout, "REACH CAL: HOLD B AT COMFORTABLE FULL REACH")) {
        return fail("compact preview hid active guided calibration protocol");
    }
    return true;
}

bool checkFullCompositionKeepsNoticeAdmissionIndependent() {
    mdojo::HudModel model;
    model.health = 0.0f;
    model.energy = 0.0f;
    model.combo = 2;
    model.focusBonusPoints = 1;
    std::snprintf(model.levelLabel, sizeof(model.levelLabel), "LEVEL 1 MARKSMAN");
    std::snprintf(model.movementPrompt, sizeof(model.movementPrompt), "TRY: SWING OVERHEAD");

    mdojo::TrackingFrame tracking;
    tracking.headsetTracked = 1;
    tracking.leftControllerTracked = 1;
    tracking.rightControllerTracked = 1;
    tracking.sourceKind = static_cast<uint8_t>(mdojo::TrackingSourceKind::Desktop);

    const mdojo::DojoHudComposition composition = mdojo::composeDojoHud({
        .model = model,
        .tracking = tracking,
        .framebufferExtent = {static_cast<uint32_t>(kFbW), static_cast<uint32_t>(kFbH)},
        .trainingFocusTitle = "FOCUS: REACH",
        .achievementBanner = "ACHIEVEMENT: STEADY",
        .sessionProgress = "SESSION 01:00",
        .sceneAssetStatus = "SCENE ROOM:GLTF SABER:GLTF",
        .meshAmbientProbe = "env",
        .trackingSourceTransitions = 1,
        .reachFocusConfidence = 0.5f,
        .reachFocusHintValid = true,
        .trackingSourceTransition = true,
        .trackingRecovery = true,
        .presentationRecovery = true,
    });

    if (!composition.noticeAdmission.trackingTransition ||
        !composition.noticeAdmission.trackingRecovery ||
        !composition.noticeAdmission.presentationRecovery ||
        composition.layout.normalCount != mdojo::HudLayout::kMaxNormalLines ||
        composition.layout.count != mdojo::HudLayout::kMaxLines) {
        return fail("full HUD composition did not retain all reserved notices");
    }
    if (!findLine(composition.layout, "SOURCE HANDOFF - MOTION HISTORY RESET") ||
        !findLine(composition.layout, "TRACKING RESTORED - RESUME TRAINING") ||
        !findLine(composition.layout, "PRESENTATION TARGETS REBUILT") ||
        !findLine(composition.layout, "SESSION 01:00") ||
        findLine(composition.layout, "AMBIENT PROBE: env")) {
        return fail("full HUD composition did not prioritize live session progress");
    }

    const mdojo::DojoHudComposition quiet = mdojo::composeDojoHud({
        .model = model,
        .tracking = tracking,
        .framebufferExtent = {static_cast<uint32_t>(kFbW), static_cast<uint32_t>(kFbH)},
    });
    if (quiet.noticeAdmission.trackingTransition || quiet.noticeAdmission.trackingRecovery ||
        quiet.noticeAdmission.presentationRecovery) {
        return fail("inactive notices reported layout admission");
    }

    const mdojo::DojoHudComposition compact = mdojo::composeDojoHud({
        .model = model,
        .tracking = tracking,
        .framebufferExtent = {static_cast<uint32_t>(kFbW), static_cast<uint32_t>(kFbH)},
        .trainingFocusTitle = "FOCUS: REACH",
        .achievementBanner = "ACHIEVEMENT: STEADY",
        .sessionProgress = "SESSION 01:00",
        .sceneAssetStatus = "SCENE ROOM:GLTF SABER:GLTF",
        .meshAmbientProbe = "env",
        .trackingSourceTransitions = 1,
        .reachFocusConfidence = 0.5f,
        .detail = mdojo::DojoHudDetail::CompactPreview,
        .reachFocusHintValid = true,
        .trackingSourceTransition = true,
        .trackingRecovery = true,
        .presentationRecovery = true,
    });
    if (!compact.noticeAdmission.trackingTransition ||
        !compact.noticeAdmission.trackingRecovery ||
        !compact.noticeAdmission.presentationRecovery ||
        !findLine(compact.layout, "SOURCE HANDOFF - MOTION HISTORY RESET") ||
        !findLine(compact.layout, "TRACKING RESTORED - RESUME TRAINING") ||
        !findLine(compact.layout, "PRESENTATION TARGETS REBUILT")) {
        return fail("compact HUD must preserve submitted recovery notices");
    }
    if (findLine(compact.layout, "TRACK DESKTOP READY H+ L+ R+") ||
        findLine(compact.layout, "REACH MAP: CALIBRATING 50%") ||
        findLine(compact.layout, "FOCUS: REACH") ||
        findLine(compact.layout, "ACHIEVEMENT: STEADY") ||
        findLine(compact.layout, "SCENE ROOM:GLTF SABER:GLTF") ||
        findLine(compact.layout, "SESSION 01:00") ||
        findLine(compact.layout, "AMBIENT PROBE: env")) {
        return fail("compact HUD leaked passive operator diagnostics");
    }

    tracking.headsetTracked = 0;
    const mdojo::DojoHudComposition compactTrackingFault = mdojo::composeDojoHud({
        .model = model,
        .tracking = tracking,
        .framebufferExtent = {static_cast<uint32_t>(kFbW), static_cast<uint32_t>(kFbH)},
        .detail = mdojo::DojoHudDetail::CompactPreview,
    });
    if (!findLine(compactTrackingFault.layout, "TRACK DESKTOP HEAD LOST H- L+ R+") ||
        !findLine(compactTrackingFault.layout, "HEAD LOST - WORLD RULES PAUSED")) {
        return fail("compact HUD hid actionable tracking loss");
    }
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkMixedDrillDesktopGuidance() && ok;
    ok = checkBarBuilder() && ok;
    ok = checkBarFractionLayout() && ok;
    ok = checkFreshGameLayout() && ok;
    ok = checkOffHandBlockStatAppearsWhenUsed() && ok;
    ok = checkSymmetryFocusRewardsOnlyVerifiedOffHandBlocks() && ok;
    ok = checkDamagedGameLayout() && ok;
    ok = checkEnergyDrainReflected() && ok;
    ok = checkTrainingFocusBannerIsBoundedAndReplayHonest() && ok;
    ok = checkAppOwnedHudLineFailsClosedWhenUnavailable() && ok;
    ok = checkTrainingFocusBannerAcceptsAbsentOptionalText() && ok;
    ok = checkFocusBonusStatsFitNarrowPreview() && ok;
    ok = checkTrackingStatusShowsProvenanceAndValidity() && ok;
    ok = checkHeadLossExplainsWorldRulePause() && ok;
    ok = checkPresentationRecoveryIsExplicitAndTransient() && ok;
    ok = checkTrackingRecoveryIsExplicitAndTransient() && ok;
    ok = checkSceneAssetStatusIsExplicitAndClassified() && ok;
    ok = checkAmbientProbeStatusIsExplicitAndStableSilent() && ok;
    ok = checkTrackingSourceContinuityIsVisibleOnlyWhenMixed() && ok;
    ok = checkReachMapCalibrationIsBoundedAndTransient() && ok;
    ok = checkReachFocusGuidanceIsCalibratedAndTrackingSafe() && ok;
    ok = checkNoticeCapacityIsReservedFromNormalContext() && ok;
    ok = checkReachFocusGuidanceUsesBoundedNormalCapacity() && ok;
    ok = checkGuidedReachCalibrationIsActionableInCompactPreview() && ok;
    ok = checkFullCompositionKeepsNoticeAdmissionIndependent() && ok;
    if (!ok) return 1;
    std::printf("hud layout contract ok\n");
    return 0;
}
