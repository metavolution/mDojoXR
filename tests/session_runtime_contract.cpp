// Contract: app/SessionRuntime.h — one accepted canonical frame advances the
// clock, game rules, stamped snapshot, and achievement latch in that order.

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>

#include "app/SessionRuntime.h"
#include "support/SessionFailureFixtures.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

bool near(double actual, double expected) {
    return std::fabs(actual - expected) <= 1.0e-6;
}

class ProbeGame final : public mdojo::GameSystem {
public:
    const mdojo::Target* practiceTarget() const override { return nullptr; }
    mdojo::HudModel hud() const override {
        mdojo::HudModel model{};
        model.score = static_cast<std::uint32_t>(ticks);
        return model;
    }

    mdojo::SessionSummary summary() const override {
        mdojo::SessionSummary summary{};
        std::strcpy(summary.mode, "basic");
        // The first tick earns FirstBlood. SessionRuntime must latch this only
        // after it snapshots the just-completed game state.
        summary.deflections = static_cast<uint32_t>(ticks);
        return summary;
    }

    int ticks = 0;
    double lastRulesTime = -1.0;
    float lastRulesDelta = -1.0f;
    int continuityBreaks = 0;
    int ticksAtLastBreak = -1;
    mdojo::KinematicContinuityBreak lastBreak = mdojo::KinematicContinuityBreak::SourceSegment;

private:
    void onKinematicContinuityBreak(mdojo::KinematicContinuityBreak reason) override {
        ++continuityBreaks;
        ticksAtLastBreak = ticks;
        lastBreak = reason;
    }

    void tick(double rulesTime, float rulesDelta,
              const mdojo::TrackingFrame&) override {
        ++ticks;
        lastRulesTime = rulesTime;
        lastRulesDelta = rulesDelta;
    }
};

bool checkCompletedStepOrderAndProvenance() {
    auto game = std::make_unique<ProbeGame>();
    ProbeGame* const probe = game.get();
    mdojo::SessionRuntime runtime(std::move(game));
    const mdojo::TrackingFrame tracking{};

    const mdojo::CompletedSessionStep first = runtime.step(10.0, tracking);
    if (probe->ticks != 1 || !near(probe->lastRulesTime, 0.0) ||
        !near(probe->lastRulesDelta, 0.0) || first.rulesDeltaSeconds != 0.0f ||
        first.continuousSampleDeltaSeconds != 0.0f || first.kinematicContinuityBroken ||
        !near(first.sourceElapsedSeconds, 0.0) || first.snapshot.combat.frames != 1 ||
        first.snapshot.movement.frames != 1 || first.view.hud.score != 1) {
        return fail("first completed step did not use zero-delta stamped provenance");
    }
    if (!runtime.achievements().unlocked().has(mdojo::AchievementId::FirstBlood)) {
        return fail("achievement did not latch from the snapshot-producing rules step");
    }

    const mdojo::CompletedSessionStep stalled = runtime.step(10.35, tracking);
    if (probe->ticks != 2 ||
        !near(probe->lastRulesDelta, mdojo::SimulationClock::kMaxStepSeconds) ||
        !near(stalled.rulesDeltaSeconds, mdojo::SimulationClock::kMaxStepSeconds) ||
        stalled.continuousSampleDeltaSeconds != 0.0f || !stalled.kinematicContinuityBroken ||
        !near(stalled.sourceElapsedSeconds, 0.35) || stalled.snapshot.combat.frames != 2 ||
        stalled.snapshot.movement.frames != 2 || stalled.view.hud.score != 2) {
        return fail("stalled completed step did not preserve bounded rules and stamped frames");
    }

    const mdojo::SimulationClock::Snapshot timing = runtime.timing();
    if (!near(timing.sourceElapsedSeconds, 0.35) ||
        !near(timing.rulesElapsedSeconds, mdojo::SimulationClock::kMaxStepSeconds) ||
        !near(timing.skippedSourceSeconds, 0.25)) {
        return fail("completed steps did not preserve source/rules timing separation");
    }

    const mdojo::SessionSnapshot final = runtime.finalSnapshot();
    if (runtime.completedSteps() != 2 || final.combat.frames != 2 ||
        final.movement.frames != 2 || !near(final.combat.durationSeconds, 0.35) ||
        !near(final.movement.durationSeconds, 0.35) || probe->ticks != 2) {
        return fail("final snapshot added a phantom completed step or changed provenance");
    }
    return true;
}

bool checkExternalContinuityBoundaryDropsObservationInterval() {
    auto game = std::make_unique<ProbeGame>();
    mdojo::SessionRuntime runtime(std::move(game));
    const mdojo::TrackingFrame tracking{};

    (void)runtime.step(20.0, tracking);
    runtime.breakKinematicContinuity();
    const mdojo::CompletedSessionStep handoff = runtime.step(20.05, tracking);

    if (!near(handoff.rulesDeltaSeconds, 0.05) ||
        handoff.continuousSampleDeltaSeconds != 0.0f ||
        !handoff.kinematicContinuityBroken ||
        !near(handoff.sourceElapsedSeconds, 0.05)) {
        return fail("external source boundary leaked cross-source observation time");
    }
    return true;
}

bool checkQueuedContinuityCausePriorityAndConsumption() {
    using Cause = mdojo::KinematicContinuityBreak;
    for (unsigned order = 0; order < 3; ++order) {
        auto game = std::make_unique<ProbeGame>();
        ProbeGame* const probe = game.get();
        mdojo::SessionRuntime runtime(std::move(game));
        mdojo::TrackingFrame tracking{};
        tracking.sourceKind = static_cast<std::uint8_t>(mdojo::TrackingSourceKind::LiveXR);
        tracking.headsetTracked = tracking.rightControllerTracked = 1;
        tracking.headsetPose.position[1] = 1.7f;
        tracking.rightController.thumbstickX = 1.0f;
        runtime.step(10.0, tracking);
        runtime.step(10.02, tracking);
        const auto navigation = probe->worldFromTracking();
        if (navigation == glm::mat4(1.0f) || probe->continuityBreaks != 0) {
            return fail("queued-cause fixture needs continuous nonidentity navigation");
        }
        if (order == 0) {
            runtime.breakKinematicContinuity(Cause::SourceSegment);
            runtime.breakKinematicContinuity(Cause::SampleGap);
        } else if (order == 1) {
            runtime.breakKinematicContinuity(Cause::SampleGap);
            runtime.breakKinematicContinuity(Cause::SourceSegment);
        } else {
            runtime.breakKinematicContinuity(Cause::SampleGap);
        }
        if (probe->ticks != 2 || probe->continuityBreaks != 0 ||
            probe->worldFromTracking() != navigation) {
            return fail("continuity request mutated the domain before its next admitted step");
        }
        const Cause expected = order < 2 ? Cause::SourceSegment : Cause::SampleGap;
        const auto handoff = runtime.step(10.04, tracking);
        if (!handoff.kinematicContinuityBroken || handoff.continuousSampleDeltaSeconds != 0.0f ||
            !near(handoff.rulesDeltaSeconds, 0.02) || probe->ticks != 3 ||
            runtime.completedSteps() != 3 || handoff.snapshot.combat.frames != 3 ||
            probe->continuityBreaks != 1 || probe->ticksAtLastBreak != 2 ||
            probe->lastBreak != expected ||
            probe->worldFromTracking() != (order < 2 ? glm::mat4(1.0f) : navigation)) {
            return fail("queued cause lost source priority, applied twice or changed gap navigation");
        }
        const auto recovered = runtime.step(10.06, tracking);
        if (recovered.kinematicContinuityBroken ||
            !near(recovered.continuousSampleDeltaSeconds, 0.02) ||
            runtime.completedSteps() != 4 || probe->ticks != 4 || probe->continuityBreaks != 1) {
            return fail("queued continuity cause was not consumed by exactly one step");
        }
    }
    return true;
}

bool checkUnavailableTimingStillCompletesOneStep() {
    // Exercise arithmetic rejection as well as invalid/reversed direct clock
    // calls. Canonical tracking remains a separate, unchanged input value.
    const double largest = std::numeric_limits<double>::max();
    const double rejectedTimes[] = {std::numeric_limits<double>::quiet_NaN(),
                                    std::numeric_limits<double>::infinity(),
                                    -std::numeric_limits<double>::infinity(),
                                    -1.0, largest, largest};
    for (unsigned scenario = 0; scenario < 6; ++scenario) {
        auto game = std::make_unique<ProbeGame>();
        ProbeGame* const probe = game.get();
        mdojo::SessionRuntime runtime(std::move(game));
        mdojo::TrackingFrame tracking{};
        tracking.sourceKind = static_cast<std::uint8_t>(mdojo::TrackingSourceKind::LiveXR);
        tracking.headsetTracked = tracking.rightControllerTracked = 1;
        tracking.headsetPose.position[1] = 1.7f;
        tracking.rightController.thumbstickX = 1.0f;
        unsigned char canonical[sizeof(tracking)];
        std::memcpy(canonical, &tracking, sizeof(tracking));

        const double seed = scenario >= 4 ? -largest : 0.0;
        (void)runtime.step(seed, tracking);
        if (scenario == 5) {
            (void)runtime.step(0.0, tracking); // Finite interval, next total overflows.
        } else if (scenario < 4) {
            (void)runtime.step(0.02, tracking); // Establish nonidentity navigation.
            if (probe->worldFromTracking() == glm::mat4(1.0f)) {
                return fail("clock-gap fixture needs established navigation");
            }
        }
        const auto before = runtime.timing();
        const auto navigation = probe->worldFromTracking();
        const auto steps = runtime.completedSteps();
        const int breaks = probe->continuityBreaks;
        const int ticks = probe->ticks;
        const auto rejected = runtime.step(rejectedTimes[scenario], tracking);
        if (!rejected.kinematicContinuityBroken || rejected.rulesDeltaSeconds != 0.0f ||
            rejected.continuousSampleDeltaSeconds != 0.0f ||
            runtime.completedSteps() != steps + 1 || probe->ticks != ticks + 1 ||
            probe->continuityBreaks != breaks + 1 || probe->ticksAtLastBreak != ticks ||
            probe->lastBreak != mdojo::KinematicContinuityBreak::SampleGap ||
            probe->lastRulesDelta != 0.0f || probe->lastRulesTime != before.sourceElapsedSeconds ||
            probe->worldFromTracking() != navigation ||
            runtime.timing().sourceElapsedSeconds != before.sourceElapsedSeconds ||
            runtime.timing().rulesElapsedSeconds != before.rulesElapsedSeconds ||
            runtime.timing().skippedSourceSeconds != before.skippedSourceSeconds ||
            !std::isfinite(rejected.sourceElapsedSeconds) ||
            rejected.sourceElapsedSeconds != before.sourceElapsedSeconds ||
            rejected.snapshot.combat.frames != steps + 1 ||
            rejected.snapshot.movement.frames != steps + 1 ||
            rejected.snapshot.combat.durationSeconds != before.sourceElapsedSeconds ||
            rejected.snapshot.movement.durationSeconds != before.sourceElapsedSeconds ||
            rejected.view.hud.score != static_cast<unsigned>(ticks + 1) ||
            std::memcmp(&tracking, canonical, sizeof(tracking)) != 0) {
            return fail("unavailable derived time must complete one unchanged-time SampleGap step");
        }
        const auto final = runtime.finalSnapshot();
        if (probe->ticks != ticks + 1 || runtime.completedSteps() != steps + 1 ||
            final.combat.frames != steps + 1 || final.movement.frames != steps + 1 ||
            final.combat.durationSeconds != before.sourceElapsedSeconds ||
            final.movement.durationSeconds != before.sourceElapsedSeconds) {
            return fail("final snapshot changed the paused completed-step provenance");
        }
        if (scenario < 4) {
            const auto recovered = runtime.step(0.04, tracking);
            if (recovered.kinematicContinuityBroken ||
                !near(recovered.rulesDeltaSeconds, 0.02) ||
                !near(recovered.continuousSampleDeltaSeconds, 0.02) ||
                !near(recovered.sourceElapsedSeconds, 0.04) ||
                runtime.completedSteps() != steps + 2 || probe->ticks != ticks + 2 ||
                probe->continuityBreaks != breaks + 1) {
                return fail("clock-gap recovery leaked a reset or changed exactly-once stepping");
            }
        }
    }
    return true;
}

bool checkFailedStepKeepsCompletedEvidence() {
    using namespace session_failure_fixture;
    unsigned cases = 0;
    for (const auto fault : {Fault::Update, Fault::Hud, Fault::Summary}) {
        for (const bool nonStandard : {false, true}) {
            for (const unsigned completed : {0U, 2U}) {
                auto game = std::make_unique<Game>();
                auto* probe = game.get();
                mdojo::SessionRuntime session(std::move(game));
                for (unsigned i = 0; i < completed; ++i)
                    (void)session.step(10.0 + .02 * i, frame(i));
                const Evidence before(session);
                if (before.hud.score != 100 + completed ||
                    std::strcmp(before.snapshot.combat.stage, "probe-stage") != 0) {
                    return fail("fixture did not retain the mode-correct baseline/completed value");
                }
                probe->arm(fault, nonStandard);
                bool original = false;
                try {
                    (void)session.step(10.0 + .02 * completed, frame(completed));
                } catch (...) {
                    original = std::current_exception() == probe->failure;
                }
                probe->poisonProjections = true;
                const auto hudReads = probe->hudReads, summaryReads = probe->summaryReads;
                bool terminal = false;
                try {
                    (void)session.step(11.0, frame(completed + 1));
                } catch (const std::logic_error&) { terminal = true; }
                if (!original || !terminal || probe->ticks != completed + 1 || !before.preserved(session) ||
                    session.requestBasicTraining({}) != mdojo::BasicTrainingRequest::Unavailable ||
                    probe->trainingRequests != 0 || probe->hudReads != hudReads ||
                    probe->summaryReads != summaryReads) {
                    return fail("domain failure changed completed evidence, exception identity or terminal policy");
                }
                ++cases;
            }
        }
    }
    std::printf("failed domain commit: %u update/HUD/summary, standard/nonstandard, zero/completed cases PASS\n", cases);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    const bool failureOnly = argc == 2 && std::strcmp(argv[1], "--failed-step-only") == 0;
    if (argc > 2 || (argc == 2 && !failureOnly)) return 1;
    if (!checkFailedStepKeepsCompletedEvidence()) return 1;
    if (failureOnly) return 0;
    if (!checkCompletedStepOrderAndProvenance()) return 1;
    if (!checkExternalContinuityBoundaryDropsObservationInterval()) return 1;
    if (!checkQueuedContinuityCausePriorityAndConsumption()) return 1;
    if (!checkUnavailableTimingStillCompletesOneStep()) return 1;
    std::puts("session runtime contract ok");
    return 0;
}
