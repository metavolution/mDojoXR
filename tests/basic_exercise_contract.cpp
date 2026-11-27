// Written/registered only in this slice; test execution remains deferred.
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include "app/SessionRuntime.h"
#include "gameplay/BasicEncounterRecipe.h"
#include "gameplay/GameSystemFactory.h"
#include "persistence/CombatSummaryWriter.h"
#include "render/DojoHud.h"

namespace {
using namespace mdojo;
bool require(bool value, const char* message) {
    if (!value) std::fprintf(stderr, "FAIL: %s\n", message);
    return value;
}
TrackingFrame tracked(std::uint64_t frame) {
    TrackingFrame f{};
    f.frameIndex = frame;
    f.headsetTracked = f.rightControllerTracked = 1;
    f.headsetPose.position[1] = 1.7f;
    f.headsetPose.orientation[3] = f.rightControllerPose.orientation[3] = 1.0f;
    f.rightControllerPose.position[0] = 5.0f; // no accidental target/bolt defense
    f.rightControllerPose.position[1] = 1.7f;
    return f;
}
bool recipes() {
    const auto baseline = makeBasicEncounterRecipe({});
    const glm::vec3 expectedMarksman0 =
        BasicEncounterLayout::kMarksmen[0].authoredPosition +
        glm::vec3(0.0f, BasicEncounterLayout::kMarksmanHeightOffsetM, 0.0f);
    if (!require(baseline.count == 2 && baseline.hoverScale == 1.0f &&
        baseline.marksmen[0].authoredPosition == expectedMarksman0,
        "default preserves authored layout with marksman height offset")) return false;
    for (auto coverage : {BasicCoverage::Front45, BasicCoverage::Front90,
                          BasicCoverage::Half180, BasicCoverage::Full360}) {
        BasicTrainingPolicy p{.coverage = coverage, .centerAzimuthDegrees = 65.0f,
                              .encounterSeed = 0xffffffffu};
        const auto a = makeBasicEncounterRecipe(p), b = makeBasicEncounterRecipe(p);
        const float width = static_cast<float>(coverage);
        const std::size_t expected = width <= 90 ? 2 : width <= 180 ? 4 : 8;
        if (!require(a.count == expected && a.hoverScale == 0.5f, "finite roster")) return false;
        for (std::size_t i = 0; i < a.count; ++i) {
            if (!require(a.marksmen[i].authoredPosition == b.marksmen[i].authoredPosition &&
                         a.marksmen[i].phase == b.marksmen[i].phase, "seed deterministic")) return false;
            // Worst horizontal hover offsets, including the radial component.
            for (int sx : {-1, 1}) for (int sz : {-1, 1}) {
                auto v = a.marksmen[i].authoredPosition - BasicEncounterLayout::kAuthoredHead;
                v += glm::vec3(sx * 0.35f, 0, sz * 0.20f);
                const float degrees = std::atan2(v.x, -v.z) * 57.2957795131f;
                const float delta = std::remainder(degrees - p.centerAzimuthDegrees, 360.0f);
                if (!require(std::abs(delta) <= width * 0.5f, "hover stays inside sector")) return false;
            }
        }
    }
    BasicTrainingPolicy invalid{.centerAzimuthDegrees = std::numeric_limits<float>::quiet_NaN()};
    return require(makeBasicEncounterRecipe(invalid).count == 0, "invalid recipe fails closed");
}
bool owner() {
    BasicTrainingState state;
    state.beginStep(900, 0.01); state.finishStep(0.01f);
    state.observe({.deflections = 2, .playerHits = 1});
    BasicTrainingPolicy p{.coverage = BasicCoverage::Front90};
    if (!require(state.request({.exercise = BasicExercise::Melee}) == BasicTrainingRequest::Unavailable,
                 "melee gate")) return false;
    if (!require(state.request(p) == BasicTrainingRequest::Queued &&
                 state.policy().coverage == BasicCoverage::AuthoredFront, "request cannot publish")) return false;
    if (!require(state.request(p) == BasicTrainingRequest::Busy && state.model().pending,
                 "pending cannot be overwritten")) return false;
    for (unsigned i = 1; i < kBasicTrainingMaxBlocks; ++i) {
        if (i > 1) {
            p.encounterSeed = i;
            if (!require(state.request(p) == BasicTrainingRequest::Queued, "admit remaining receipt")) return false;
        }
        state.beginStep(900 + i, 0.01 + i * 0.01);
        if (!require(state.canCommit(), "receipt preadmission")) return false;
        state.commit(); state.finishStep(0.01f);
    }
    p.encounterSeed = 100;
    if (!require(state.request(p) == BasicTrainingRequest::HistoryFull &&
                 state.summary().blockCount == 8 && !state.model().pending,
                 "overflow rejects without deleting history")) return false;
    bool fit = false;
    const auto json = basicTrainingSummaryJson(state.summary(), fit);
    if (!require(fit && json.find("\"blockCount\":8") != std::string::npos,
                 "full receipt ledger serializes without large stack scratch")) return false;
    auto bad = state.summary();
    bad.blockCount = 9;
    (void)basicTrainingSummaryJson(bad, fit);
    if (!require(!fit, "bad receipt bound refuses serialization")) return false;
    return require(state.summary().blocks[0].counts.deflections == 2 &&
                   state.summary().blocks[0].counts.playerHits == 1,
                   "old physical counts preserved");
}
bool damagedPlayer() {
    SimpleDojoMode game;
    double time = 0;
    for (unsigned frame = 1; frame < 1200 && game.health() == 100.0f; ++frame) {
        time += 0.02;
        game.update(time, 0.02f, 0.02f, tracked(frame));
    }
    if (!require(game.health() > 0 && game.health() < 100, "fixture has actual damage")) return false;
    const float hp = game.health();
    const auto before = game.summary();
    if (!require(game.requestBasicTraining({.coverage = BasicCoverage::Half180}) ==
                 BasicTrainingRequest::Queued, "damaged player queues selection")) return false;
    game.update(time + 0.02, 0.02f, 0.02f, tracked(1201));
    const auto after = game.summary();
    return require(game.health() == hp && before.hitsTaken == after.hitsTaken &&
                   before.score == after.score && after.basicTraining.blockCount == 2,
                   "selection cancels pressure without a health refill or counter reset");
}
bool runtime() {
    GameSystemSpec custom;
    custom.basicTraining = {.coverage = BasicCoverage::Front45, .encounterSeed = 9};
    auto initiallySelected = makeGameSystem(custom);
    if (!require(initiallySelected->basicTraining().policy.encounterSeed == 9,
                 "factory consumes resolved initial training policy")) return false;
    custom.basicTraining.exercise = BasicExercise::Melee;
    auto unavailable = makeGameSystem(custom);
    if (!require(unavailable->basicTraining().policy.coverage == BasicCoverage::AuthoredFront,
                 "unavailable initial policy resolves to playable baseline")) return false;
    SessionRuntime session(makeGameSystem({}));
    auto step = session.step(0.0, tracked(0));
    step = session.step(0.02, tracked(1));
    const auto health = step.snapshot.combat.hullRemaining;
    const auto score = step.snapshot.combat.score;
    BasicTrainingPolicy policy{.coverage = BasicCoverage::Full360, .encounterSeed = 42};
    if (!require(session.requestBasicTraining(policy) == BasicTrainingRequest::Queued,
                 "shared runtime request seam")) return false;
    auto missing = tracked(2); missing.rightControllerTracked = 0;
    step = session.step(0.04, missing);
    if (!require(step.view.basicTraining.pending && step.view.combat.drones.size() == 2,
                 "dropout cannot commit")) return false;
    step = session.step(0.06, tracked(3));
    if (!require(!step.view.basicTraining.pending && step.view.combat.drones.size() == 8 &&
                 step.snapshot.combat.hullRemaining == health && step.snapshot.combat.score == score &&
                 step.snapshot.combat.basicTraining.blockCount == 2,
                 "safe publication retains durable session")) return false;
    for (const auto& drone : step.view.combat.drones) {
        if (!require(drone.variant == DroneVariant::Marksman && drone.shootIn > 2.8f,
                     "sector publication preserves longer startup grace")) return false;
    }
    const auto frames = step.snapshot.combat.frames;
    session.breakKinematicContinuity();
    step = session.step(0.08, tracked(0)); // source frame index can restart
    bool fit = false;
    const auto json = combatSummaryJson(step.snapshot.combat, &fit);
    if (!require(fit && json.find("\"blockCount\":2") != std::string::npos &&
                 step.snapshot.combat.frames == frames + 1 &&
                 step.snapshot.combat.basicTraining.blockCount == 2 &&
                 step.view.combat.drones.size() == 8, "reanchor is same exercise/session")) return false;
    const auto frozen = step.snapshot.combat.basicTraining;
    (void)session.requestBasicTraining({.exercise = BasicExercise::Mixed});
    return require(frozen.blocks[1].policy.encounterSeed == 42 &&
                   !session.game().basicTraining().mixedAvailable,
                   "snapshot values retained; unfinished exercise remains unavailable");
}
bool bilateralSymmetryCurriculumAndHud() {
    BilateralSpatialSymmetry sym;
    TrackingFrame f = tracked(0);
    f.leftControllerTracked = 1;
    f.leftControllerPose.orientation[3] = 1.0f;
    // Right hand in FRONT-RIGHT HIGH (x > 0, y > head - 0.15, z < 0);
    // Left hand in FRONT LOW (x ~ 0, y <= head - 0.35, z < 0).
    f.rightControllerPose.position[0] = 0.45f;
    f.rightControllerPose.position[1] = 1.75f;
    f.rightControllerPose.position[2] = -0.45f;
    f.leftControllerPose.position[0] = -0.02f;
    f.leftControllerPose.position[1] = 1.20f;
    f.leftControllerPose.position[2] = -0.55f;
    sym.update(0.1f, f); // anchor previous observable
    for (int i = 0; i < 105; ++i) {
        sym.update(0.1f, f);
    }
    const auto deficit = sym.weakestLeftDeficit();
    if (!require(deficit.valid && deficit.deficit01 > 0.9f &&
                 deficit.mirroredLeftDir.x < 0.0f,
                 "weakestLeftDeficit identifies un-mirrored left-hand target direction")) {
        return false;
    }

    BasicDrillProgress drill;
    const BasicDrillPolicy pol = resolveBasicDrillPolicy({.symmetryEmphasis = 1.0f});
    for (std::uint32_t i = 0; i < pol.reachTargetGoal; ++i) {
        (void)drill.observeTargetAction(pol, false);
    }
    (void)drill.observeDefenseActions(pol, 0, 2, true);
    const auto drillModel = drill.model(pol);
    const auto drillSummary = drill.summary(pol);
    if (!require(drillModel.spatialSymmetryQualified &&
                 drillSummary.spatialSymmetryQualifiedBlocks == 2,
                 "BasicDrillProgress tracks spatialSymmetryQualifiedBlocks")) {
        return false;
    }

    HudLayout layout{};
    appendBilateralSymmetryGuidance(layout, deficit, MovementPromptId::None, f, 1280.0f, 720.0f);
    if (!require(layout.count == 1 &&
                 std::string(layout.lines[0].text).find("LEFT SYMMETRY FOCUS:") == 0,
                 "appendBilateralSymmetryGuidance emits coaching line when idle")) {
        return false;
    }
    HudLayout suppressed{};
    appendBilateralSymmetryGuidance(suppressed, deficit, MovementPromptId::OffHandPassive, f, 1280.0f, 720.0f);
    if (!require(suppressed.count == 0,
                 "appendBilateralSymmetryGuidance yields to active corrective prompt")) {
        return false;
    }

    // Verify SimpleDojoMode warps the left-lane practice target (m_targets[1])
    // toward the un-mirrored left-hand high quadrant on respawn when symmetry
    // deficit is active.
    SimpleDojoMode dojo;
    dojo.setSessionTuning({.symmetryEmphasis = 1.0f});
    double t = 0.0;
    for (std::uint64_t step = 0; step < 110; ++step) {
        TrackingFrame tf = f;
        tf.frameIndex = step;
        t += 0.1;
        dojo.update(t, 0.1f, tf);
    }
    const auto targetsBefore = dojo.practiceTargets();
    if (!require(targetsBefore.size() == 2 && dojo.bilateralSpatialDeficit().valid,
                 "SimpleDojoMode exposes two practice targets and valid bilateralSpatialDeficit")) {
        return false;
    }
    // Strike the left-lane target (targetsBefore[1] at (-0.95, 1.35, -0.35)) and advance past kRespawnSeconds.
    TrackingFrame strike = f;
    strike.frameIndex = 110;
    strike.rightControllerPose.position[0] = targetsBefore[1].position.x;
    strike.rightControllerPose.position[1] = targetsBefore[1].position.y;
    strike.rightControllerPose.position[2] = targetsBefore[1].position.z;
    t += 0.05;
    dojo.update(t, 0.05f, strike);
    for (std::uint64_t step = 111; step < 122; ++step) {
        TrackingFrame waitFrame = f;
        waitFrame.frameIndex = step;
        t += 0.1;
        dojo.update(t, 0.1f, waitFrame);
    }
    const auto targetsAfter = dojo.practiceTargets();
    const glm::vec3 unwarpedLeftSpot = BasicEncounterLayout::kTargetSpots[3]; // (-1.00, 1.50, -0.25)
    return require(targetsAfter.size() == 2 && targetsAfter[1].alive &&
                   targetsAfter[1].position.x <= -BasicEncounterLayout::kTargetLaneInnerX &&
                   targetsAfter[1].position.y > unwarpedLeftSpot.y,
                   "left-lane practice target warps upward toward un-mirrored HIGH-LEFT quadrant on respawn");
}
}
int main() {
    return recipes() && owner() && runtime() && damagedPlayer() &&
           bilateralSymmetryCurriculumAndHud() ? 0 : 1;
}
