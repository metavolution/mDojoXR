// Headless Reach Explorer: real grid -> completed step -> bounded host HUDs.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>

#include "app/SessionRuntime.h"
#include "gameplay/SimpleDojoMode.h"
#include "render/DojoHudComposition.h"
#include "render/QuestHudComposition.h"

namespace {
using namespace mdojo;
int checks = 0;
int failures = 0;
void expect(bool value, const char* message) {
    ++checks;
    if (!value) {
        ++failures;
        std::fprintf(stderr, "FAIL: %s\n", message);
    }
}

TrackingFrame atCell(int sector, int band, TrackingSourceKind source = TrackingSourceKind::LiveXR,
                     float yawDegrees = 0.0f) {
    TrackingFrame frame;
    frame.headsetTracked = frame.rightControllerTracked = frame.leftControllerTracked = 1;
    frame.sourceKind = static_cast<uint8_t>(source);
    frame.headsetPose.position[1] = 1.6f;
    const float yaw = glm::radians(yawDegrees);
    frame.headsetPose.orientation[1] = std::sin(yaw * 0.5f);
    frame.headsetPose.orientation[3] = std::cos(yaw * 0.5f);
    const auto local = ReachGridGeometry::centroidDirection(
        static_cast<uint8_t>(sector), static_cast<uint8_t>(band)) * 0.6f;
    frame.rightControllerPose.position[0] = std::cos(yaw) * local.x + std::sin(yaw) * local.z;
    frame.rightControllerPose.position[1] = 1.6f + local.y;
    frame.rightControllerPose.position[2] = -std::sin(yaw) * local.x + std::cos(yaw) * local.z;
    return frame;
}

void observe(ReachCoverage& coverage, const TrackingFrame& frame, int count) {
    coverage.update(0.0f, frame);
    for (int i = 0; i < count; ++i) coverage.update(0.1f, frame);
}

ReachExplorationModel fullMap(TrackingSourceKind source) {
    ReachCoverage coverage;
    for (int band = 0; band < ReachCoverage::kBands; ++band)
        for (int sector : ReachCoverage::kEnvelopeSectors)
            observe(coverage, atCell(sector, band, source), 11);
    return coverage.explorationModel();
}

void checkGrid() {
    ReachCoverage empty;
    expect(!empty.explorationModel().available && !empty.explorationModel().ready,
           "empty grid has no observation feedback");
    for (int band = 0; band < 4; ++band) {
        for (int slot = 0; slot < 5; ++slot) {
            ReachCoverage coverage;
            const auto frame = atCell(ReachCoverage::kEnvelopeSectors[slot], band,
                                      TrackingSourceKind::LiveXR, 90.0f);
            observe(coverage, frame, 4);
            expect(coverage.explorationModel().coveredCells() == 0,
                   "less than half a second cannot visit a cell");
            coverage.update(0.1f, frame);
            const auto model = coverage.explorationModel();
            expect(model.coveredMask == (uint32_t{1} << (band * 5 + slot)),
                   "turned-head cells use band-major left-to-right identities");
            expect(model.coveredInBand(band) == 1 && model.coveredCells() == 1 && !model.ready,
                   "single-cell counts reflect dwell but stay below warm-up gate");
            expect(model.coveredCells() == 20 - coverage.envelopeDeadCellCount(),
                   "presentation and existing grid verdict agree");
        }
    }
    ReachCoverage behind;
    observe(behind, atCell(4, 2), 210);
    expect(behind.explorationModel().ready && behind.explorationModel().coveredCells() == 0,
           "behind-player dwell warms observation but never fills the front map");
    const auto full = fullMap(TrackingSourceKind::LiveXR);
    expect(full.complete() && full.coveredCells() == 20,
           "all twenty warmed front cells produce map completion");
    for (int band = 0; band < 4; ++band)
        expect(full.coveredInBand(band) == 5, "full map has exactly five cells per band");
    expect(full.coveredInBand(-1) == 0 && full.coveredInBand(4) == 0,
           "invalid band queries are bounded");

    ReachCoverage earlyFull;
    for (int band = 0; band < 4; ++band)
        for (int sector : ReachCoverage::kEnvelopeSectors)
            observe(earlyFull, atCell(sector, band), 6);
    expect(earlyFull.explorationModel().coveredCells() == 20 &&
           !earlyFull.explorationModel().complete(), "full grid alone cannot bypass warm-up");
}

void checkObservationAndProvenance() {
    ReachCoverage coverage;
    auto frame = atCell(0, 1);
    observe(coverage, frame, 4);
    const auto before = coverage.explorationModel();
    frame.rightControllerTracked = 0;
    frame.sourceKind = static_cast<uint8_t>(TrackingSourceKind::MockSaber);
    coverage.update(10.0f, frame);
    frame.rightControllerTracked = 1;
    coverage.update(10.0f, frame);
    coverage.update(0.0f, frame);
    coverage.update(std::numeric_limits<float>::quiet_NaN(), frame);
    coverage.update(std::numeric_limits<float>::infinity(), frame);
    expect(coverage.explorationModel().coveredMask == before.coveredMask &&
           coverage.explorationModel().sourceMask == before.sourceMask &&
           std::fabs(coverage.trackedSeconds() - 0.4f) < 0.00001f,
           "dropout, reacquisition, zero and nonfinite intervals add no evidence or source");
    coverage.breakKinematicContinuity();
    coverage.update(0.1f, frame);
    expect(coverage.explorationModel().sourceMask == ReachExplorationModel::kLiveSource,
           "handoff anchor alone cannot contribute synthetic evidence");
    coverage.update(0.1f, frame);
    expect(std::strcmp(coverage.explorationModel().sourceLabel(), "MIX") == 0,
           "positive synthetic observation makes prior XR evidence explicitly mixed");
    frame.sourceKind = 0;
    coverage.breakKinematicContinuity();
    observe(coverage, frame, 2);
    expect(std::strcmp(coverage.explorationModel().sourceLabel(), "MIX") == 0,
           "returning to XR never erases synthetic source history");
    for (auto source : {TrackingSourceKind::MockSaber, TrackingSourceKind::Desktop,
                        TrackingSourceKind::MockGuardDrill}) {
        ReachCoverage synthetic;
        observe(synthetic, atCell(0, 0, source), 1);
        expect(std::strcmp(synthetic.explorationModel().sourceLabel(), "SIM") == 0,
               "every known synthetic source is labelled SIM");
    }
    frame.sourceKind = 255;
    coverage.update(0.1f, frame);
    expect(coverage.explorationModel().sourceLabel() == nullptr,
           "unknown source fails closed rather than claiming XR or SIM");
}

void checkText() {
    auto model = fullMap(TrackingSourceKind::MockGuardDrill);
    char text[64];
    expect(formatReachExploration(model, text, sizeof(text)) &&
           std::strcmp(text, "SIM REACH MAP COMPLETE 20/20") == 0,
           "simulation completion is explicitly spatial simulated evidence");
    model.coveredMask = (1u << 1) | (1u << 2) | (1u << 7) | (1u << 19) | (1u << 31);
    expect(formatReachExploration(model, text, sizeof(text)) &&
           std::strcmp(text, "SIM REACH 4/20 | OPEN HIGH FRONT") == 0,
           "text identifies an open area in the least-covered band and ignores extra bits");
    expect(formatReachExploration(model, text, sizeof(text), true) &&
           std::strncmp(text, "REVIEW SIM REACH 4/20", 20) == 0,
           "replay identifies reviewed source evidence explicitly");
    model.ready = false;
    expect(!formatReachExploration(model, text, sizeof(text)) && text[0] == '\0',
           "warming models clear stale feedback");
    model.ready = true;
    model.sourceMask = 0x10;
    expect(!formatReachExploration(model, text, sizeof(text)), "unlabelled evidence stays hidden");
    model.sourceMask = 1;
    char tiny[4] = {'x', 'x', 'x', 'x'};
    expect(!formatReachExploration(model, tiny, sizeof(tiny)) && tiny[0] == '\0',
           "short destination rejects partial feedback");
    expect(!formatReachExploration(model, nullptr, 64) &&
           !formatReachExploration(model, tiny, 0), "invalid text destinations are safe");
}

void checkOpenAreaSelection() {
    auto model = fullMap(TrackingSourceKind::LiveXR);
    model.coveredMask = uint32_t{1} << 31;
    const auto first = nextReachExplorationArea(model);
    expect(first && first->band == 1 && first->sectorSlot == 2,
           "empty warm map starts in the mid/front area, ignoring non-envelope bits");
    model.coveredMask = 0;
    for (int count = 0; count < ReachExplorationModel::kCells; ++count) {
        const auto before = model;
        const auto area = nextReachExplorationArea(model);
        expect(area && area->band < 4 && area->sectorSlot < 5,
               "each incomplete map selects a bounded front-envelope area");
        if (!area || area->band >= 4 || area->sectorSlot >= 5) break;
        const auto bit = uint32_t{1} << (area->band * 5 + area->sectorSlot);
        expect((model.coveredMask & bit) == 0, "suggested area must still be open");
        for (int repeat = 0; repeat < 3; ++repeat) {
            const auto again = nextReachExplorationArea(model);
            expect(again && again->band == area->band && again->sectorSlot == area->sectorSlot &&
                   model.coveredMask == before.coveredMask && model.sourceMask == before.sourceMask,
                   "repeated selection is deterministic and cannot advance coverage");
        }
        model.coveredMask |= bit;
        int least = 5, most = 0;
        for (int band = 0; band < 4; ++band) {
            const int covered = model.coveredInBand(band);
            if (covered < least) least = covered;
            if (covered > most) most = covered;
        }
        expect(most - least <= 1 && model.coveredCells() == count + 1,
               "following hints balances bands without revisiting covered cells");
    }
    expect(model.complete() && !nextReachExplorationArea(model),
           "complete maps have no invented next goal");

    constexpr const char* bands[] = {"LOW", "MID", "HIGH", "OVERHEAD"};
    constexpr const char* sectors[] = {"LEFT", "FRONT LEFT", "FRONT", "FRONT RIGHT", "RIGHT"};
    for (int band = 0; band < 4; ++band) {
        for (int slot = 0; slot < 5; ++slot) {
            model.coveredMask = ReachExplorationModel::kCellMask & ~(uint32_t{1} << (band * 5 + slot));
            model.sourceMask = ReachExplorationModel::kLiveSource | 2;
            const auto area = nextReachExplorationArea(model);
            expect(area && area->band == band && area->sectorSlot == slot,
                   "every single-hole map identifies its exact body-relative area");
            char text[64], expected[64];
            std::snprintf(expected, sizeof(expected), "REVIEW MIX REACH 19/20 | OPEN %s %s",
                          bands[band], sectors[slot]);
            expect(formatReachExploration(model, text, sizeof(text), true) &&
                   std::strcmp(text, expected) == 0,
                   "all area names and the longest review/provenance prefix fit existing text storage");
        }
    }
    model.available = false;
    expect(!nextReachExplorationArea(model), "unavailable evidence cannot offer an area");
    model.available = true;
    model.ready = false;
    expect(!nextReachExplorationArea(model), "warming evidence cannot offer an area");
    model.ready = true;
    for (uint8_t source : {uint8_t{0}, uint8_t{0x10}, uint8_t{0x11}}) {
        model.sourceMask = source;
        expect(!nextReachExplorationArea(model), "missing or unknown provenance withholds guidance");
    }
}

void checkOpenAreaThresholdStability() {
    ReachCoverage coverage;
    observe(coverage, atCell(0, 1), 210);
    const auto area = nextReachExplorationArea(coverage.explorationModel());
    expect(area && area->band == 0 && area->sectorSlot == 2,
           "real warmed mid/front dwell exposes the low/front gap");
    if (!area) return;
    const auto nextFrame = atCell(ReachCoverage::kEnvelopeSectors[area->sectorSlot], area->band);
    for (int i = 0; i < 4; ++i) {
        coverage.update(.1f, nextFrame);
        const auto partial = nextReachExplorationArea(coverage.explorationModel());
        expect(partial && partial->band == area->band && partial->sectorSlot == area->sectorSlot,
               "subthreshold dwell cannot move the displayed area");
    }
    coverage.breakKinematicContinuity();
    coverage.update(.1f, nextFrame);
    const auto anchor = nextReachExplorationArea(coverage.explorationModel());
    expect(anchor && anchor->band == area->band && anchor->sectorSlot == area->sectorSlot,
           "a continuity anchor cannot complete a hinted area");
    coverage.update(.1f, nextFrame);
    const auto visited = coverage.explorationModel();
    const auto next = nextReachExplorationArea(visited);
    expect(visited.coveredCells() == 2 && next && next->band == 2 && next->sectorSlot == 2,
           "crossing existing dwell threshold advances to the next underrepresented band");
}

SessionReadView quietBasic() {
    SessionReadView view;
    view.basicPlayer.available = view.basicDrill.available = view.saberValid = true;
    view.hud.health = view.hud.energy = 100.0f;
    view.reachExploration = fullMap(TrackingSourceKind::LiveXR);
    return view;
}

bool hasMap(const QuestHudComposition& hud) {
    for (std::size_t i = 0; i < hud.lineCount; ++i)
        if (std::strstr(hud.lines[i].text.data(), " REACH ") &&
            std::strstr(hud.lines[i].text.data(), "/20")) return true;
    return false;
}
const HudLine* mapLine(const HudLayout& layout) {
    for (std::size_t i = 0; i < layout.count; ++i)
        if (std::strstr(layout.lines[i].text, " REACH ") &&
            std::strstr(layout.lines[i].text, "/20")) return &layout.lines[i];
    return nullptr;
}

void checkHostPriority() {
    auto session = quietBasic();
    auto tracking = atCell(0, 1);
    auto quest = composeQuestHud(session, tracking, false);
    expect(quest.lineCount == 3 && hasMap(quest) && quest.lines[2].tone == QuestHudTone::Success,
           "quiet Basic Quest admits complete map without expanding three lines");
    session.reachExploration = fullMap(TrackingSourceKind::Desktop);
    quest = composeQuestHud(session, tracking, false);
    expect(std::strstr(quest.lines[2].text.data(), "SIM REACH MAP") != nullptr,
           "Quest never labels a desktop training map as observed XR");
    session.reachExploration.sourceMask |= ReachExplorationModel::kLiveSource;
    quest = composeQuestHud(session, tracking, false);
    expect(std::strstr(quest.lines[2].text.data(), "MIX REACH MAP") != nullptr,
           "Quest explains a mixed-source map");
    session.reachExploration = fullMap(TrackingSourceKind::LiveXR);
    expect(!hasMap(composeQuestHud(session, tracking, true)), "recording warning wins over map");
    tracking.headsetTracked = 0;
    expect(!hasMap(composeQuestHud(session, tracking, false)), "head warning wins over map");
    tracking.headsetTracked = 1;
    tracking.rightControllerTracked = 0;
    expect(!hasMap(composeQuestHud(session, tracking, false)), "controller warning wins over map");
    tracking.rightControllerTracked = 1;
    expect(!hasMap(composeQuestHud(session, tracking, false, {.enabled = true})),
           "explicit research controls retain their slot");
    session.reachExploration.ready = false;
    expect(!hasMap(composeQuestHud(session, tracking, false)), "Quest hides warming evidence");
    session.reachExploration.ready = true;
    for (int reason = 0; reason < 9; ++reason) {
        auto blocked = session;
        switch (reason) {
            case 0: blocked.basicPlayer.recovering = true; break;
            case 1: blocked.basicPlayer.interactionPaused = true; break;
            case 2: blocked.basicDrill.phase = BasicDrillPhase::Defense; break;
            case 3: blocked.combat.incomingBolts = 1; break;
            case 4: blocked.basicDrill.phaseFlash01 = 1.0f; break;
            case 5: blocked.basicDrill.completionFlash01 = 1.0f; break;
            case 6: blocked.movementPrompt = MovementPromptId::ReachOverhead; break;
            case 7: blocked.basicDrill.focusStrength01 = 0.5f; break;
            case 8: blocked.runComplete = true; break;
        }
        expect(basicReachExploration(blocked) == nullptr &&
               !hasMap(composeQuestHud(blocked, tracking, false)),
               "Basic training, continuity and combat priorities suppress map on both hosts");
    }

    DojoHudCompositionInput input{.model = session.hud, .tracking = tracking,
                                 .framebufferExtent = {640, 480},
                                 .detail = DojoHudDetail::CompactPreview,
                                 .reachExploration = basicReachExploration(session)};
    auto desktop = composeDojoHud(input);
    const auto* line = mapLine(desktop.layout);
    expect(line != nullptr && line->anchorPx.x >= hud::kMarginPx - 0.01f &&
           line->anchorPx.x + hud::textWidthPx(line->text, line->pxSize) <= 640 - hud::kMarginPx + 0.01f,
           "compact desktop map fits a narrow viewport");
    input.replayPresentation = true;
    desktop = composeDojoHud(input);
    line = mapLine(desktop.layout);
    expect(line != nullptr && std::strncmp(line->text, "REVIEW XR", 9) == 0,
           "compact replay keeps review explicit even when operator provenance is hidden");
    input.replayPresentation = false;
    input.trackingRecovery = input.trackingSourceTransition = input.presentationRecovery = true;
    desktop = composeDojoHud(input);
    expect(mapLine(desktop.layout) == nullptr && desktop.noticeAdmission.trackingRecovery &&
           desktop.noticeAdmission.trackingTransition && desktop.noticeAdmission.presentationRecovery,
           "all three desktop continuity notices survive and suppress optional map");
    input.trackingRecovery = input.trackingSourceTransition = input.presentationRecovery = false;
    input.guidedReachCalibration.phase = GuidedReachCalibrationPhase::Sampling;
    expect(mapLine(composeDojoHud(input).layout) == nullptr, "guided acquisition displaces desktop map");
    input.guidedReachCalibration.phase = GuidedReachCalibrationPhase::Disabled;
    input.recordingFailed = true;
    expect(mapLine(composeDojoHud(input).layout) == nullptr, "desktop recording warning hides map");
    input.recordingFailed = false;
    tracking.rightControllerTracked = 0;
    expect(mapLine(composeDojoHud(input).layout) == nullptr, "desktop tracking warning hides map");
    tracking.rightControllerTracked = 1;
    session.reachExploration.ready = false;
    expect(mapLine(composeDojoHud(input).layout) == nullptr, "desktop warm-up hides map");
}

void checkCompletedStep() {
    SessionRuntime runtime(std::make_unique<SimpleDojoMode>());
    auto frame = atCell(0, 1);
    auto savedFrame = frame;
    CompletedSessionStep completed;
    for (int i = 0; i <= 1100; ++i) completed = runtime.step(i * 0.02, frame);
    const auto retained = completed.view.reachExploration;
    expect(retained.ready && retained.coveredCells() == 1 && retained.sourceMask == 1,
           "completed Basic step publishes the real warmed reach model");
    expect(retained.coveredCells() == 20 - static_cast<int>(completed.snapshot.movement.reachDeadCellCount),
           "new copied view agrees with existing durable movement truth");
    const auto before = runtime.finalSnapshot();
    for (int i = 0; i < 10; ++i) {
        (void)composeQuestHud(completed.view, frame, false);
        (void)composeDojoHud({.model = completed.view.hud, .tracking = frame,
                             .framebufferExtent = {1920, 1080},
                             .reachExploration = basicReachExploration(completed.view)});
    }
    const auto after = runtime.finalSnapshot();
    expect(before.combat.score == after.combat.score &&
           before.movement.reachTrackedSeconds == after.movement.reachTrackedSeconds &&
           before.movement.reachDeadCellCount == after.movement.reachDeadCellCount &&
           std::memcmp(&frame, &savedFrame, sizeof(frame)) == 0 && runtime.completedSteps() == 1101,
           "repeated host composition cannot advance rules, alter coverage or rewrite canonical frame");

    runtime.breakKinematicContinuity();
    frame = atCell(2, 3, TrackingSourceKind::Desktop);
    completed = runtime.step(22.02, frame);
    expect(completed.kinematicContinuityBroken && completed.view.reachExploration.sourceMask == 1,
           "completed handoff anchor contributes no source evidence");
    completed = runtime.step(22.04, frame);
    expect(std::strcmp(completed.view.reachExploration.sourceLabel(), "MIX") == 0 &&
           retained.sourceMask == 1 && retained.coveredCells() == 1,
           "later source evidence changes current model without mutating retained value");
    const float trackedBeforeGap = completed.snapshot.movement.reachTrackedSeconds;
    completed = runtime.step(24.0, frame);
    expect(completed.kinematicContinuityBroken &&
           completed.snapshot.movement.reachTrackedSeconds == trackedBeforeGap,
           "session sample gap cannot manufacture reach observation");
}

void checkOpenAreaHostProjection() {
    auto session = quietBasic();
    session.reachExploration.sourceMask = ReachExplorationModel::kLiveSource | 2;
    session.reachExploration.coveredMask &= ~(uint32_t{1} << (3 * 5 + 3));
    const auto tracking = atCell(0, 1, TrackingSourceKind::LiveXR, 90.0f);
    const auto saved = session.reachExploration;
    const auto quest = composeQuestHud(session, tracking, false);
    expect(quest.lineCount == 3 && quest.lines[2].tone == QuestHudTone::FocusReach &&
           std::strcmp(quest.lines[2].text.data(),
                       "MIX REACH 19/20 | OPEN OVERHEAD FRONT RIGHT") == 0,
           "Quest projects a body-relative open area into its existing quiet third line");
    expect(!hasMap(composeQuestHud(session, tracking, true)),
           "recording warnings displace the new area hint too");
    DojoHudCompositionInput input{.model = session.hud, .tracking = tracking,
                                 .framebufferExtent = {640, 480},
                                 .detail = DojoHudDetail::CompactPreview,
                                 .replayPresentation = true,
                                 .reachExploration = basicReachExploration(session)};
    const auto desktop = composeDojoHud(input);
    const auto* line = mapLine(desktop.layout);
    expect(line != nullptr &&
           std::strcmp(line->text, "REVIEW MIX REACH 19/20 | OPEN OVERHEAD FRONT RIGHT") == 0 &&
           line->anchorPx.x + hud::textWidthPx(line->text, line->pxSize) <= 640 - hud::kMarginPx + .01f,
           "desktop keeps review/source/area explicit within a narrow viewport");
    input.recordingFailed = true;
    expect(mapLine(composeDojoHud(input).layout) == nullptr,
           "desktop warning priority still wins over open-area feedback");
    expect(session.reachExploration.coveredMask == saved.coveredMask &&
           session.reachExploration.sourceMask == saved.sourceMask,
           "both host projections leave the completed map unchanged");
}
}  // namespace

int main() {
    checkGrid();
    checkObservationAndProvenance();
    checkText();
    checkOpenAreaSelection();
    checkOpenAreaThresholdStability();
    checkHostPriority();
    checkCompletedStep();
    checkOpenAreaHostProjection();
    std::printf("reach_explorer_contract: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
