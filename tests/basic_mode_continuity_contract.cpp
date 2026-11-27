// Headless behavioral contract: missing sample time preserves Basic's world;
// a new source segment re-anchors it. Neither may bridge contact history.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>

#include "app/SessionRuntime.h"
#include "gameplay/SimpleDojoMode.h"

namespace {
using namespace mdojo;

void require(bool good, const char* why) {
    if (!good) throw std::runtime_error(why);
}

bool near(const glm::vec3& a, const glm::vec3& b) {
    return glm::length(a - b) < 1.0e-5f;
}

TrackingFrame sample() {
    TrackingFrame frame{};
    frame.headsetTracked = frame.rightControllerTracked = 1;
    frame.headsetPose.position[1] = 1.7f;
    frame.rightControllerPose.position[0] = -3.0f;
    frame.rightControllerPose.position[1] = 1.35f;
    frame.rightControllerPose.position[2] = .2f;
    return frame;
}

void temporalGapAndSourcePriority() {
    auto owned = std::make_unique<SimpleDojoMode>();
    auto& game = *owned;
    SessionRuntime runtime(std::move(owned));
    auto frame = sample();
    double time = 10.0;
    runtime.step(time, frame);
    runtime.step(time += .01, frame);
    frame.rightController.thumbstickX = 1.0f;
    for (int i = 0; i < 20; ++i) runtime.step(time += .01, frame);
    require(game.practiceTargets().size() == 2, "fixture needs both anchored targets");
    const auto world = game.basicPlayer().worldFromAuthored;
    const auto navigation = game.worldFromTracking();
    require(navigation != glm::mat4(1.0f), "fixture needs accumulated navigation");
    const std::array<glm::vec3, 2> targets = {
        game.practiceTargets()[0].position, game.practiceTargets()[1].position};
    const auto steps = runtime.completedSteps();

    frame.headsetPose.position[0] = 1.0f;
    frame.headsetPose.position[2] = -1.0f;
    frame.headsetPose.orientation[1] = std::sin(.6f);
    frame.headsetPose.orientation[3] = std::cos(.6f);
    const auto canonical = frame;
    const auto gap = runtime.step(time += .4, frame);
    require(gap.kinematicContinuityBroken && gap.continuousSampleDeltaSeconds == 0.0f,
            "long gap must invalidate physical observation");
    require(runtime.completedSteps() == steps + 1, "gap must produce exactly one step");
    require(game.worldFromTracking() == navigation, "gap cannot erase or integrate navigation");
    require(game.basicPlayer().worldFromAuthored == world, "gap cannot re-anchor the world");
    require(near(game.practiceTargets()[0].position, targets[0]) &&
            near(game.practiceTargets()[1].position, targets[1]), "gap cannot relocate targets");
    require(std::memcmp(&frame, &canonical, sizeof(frame)) == 0, "canonical input must remain unchanged");

    // Zero sample time is another derivative break, not a new coordinate origin.
    runtime.step(time, frame);
    require(game.basicPlayer().worldFromAuthored == world && game.worldFromTracking() == navigation,
            "repeated timestamp must preserve world and viewpoint");

    runtime.breakKinematicContinuity();
    frame.headsetTracked = 0;
    const auto source = runtime.step(time += .4, frame);
    require(source.kinematicContinuityBroken && source.continuousSampleDeltaSeconds == 0.0f,
            "source/gap boundary must suppress derivative time");
    require(game.worldFromTracking() == glm::mat4(1.0f), "source wins over simultaneous sample gap");
    require(game.practiceTargets().empty() && game.drones().empty(),
            "new source without trusted head must expose no old encounter");
    frame.headsetTracked = 1;
    frame.rightController.thumbstickX = 0.0f;
    runtime.step(time += .01, frame);
    require(game.practiceTargets().size() == 2 && game.drones().size() == 2,
            "trusted new source must reacquire the encounter");
    require(game.basicPlayer().worldFromAuthored != world, "new source must use its new origin");
    game.breakKinematicContinuity();
    require(game.practiceTargets().empty(), "default public break retains source-reset meaning");
}

class BasicFixture : public SimpleDojoMode {
public:
    void addDeadActor() {
        auto& dead = m_arena.addDrone(DroneVariant::Buzzsaw, glm::vec3(20, 2, -5), 0.0f);
        dead.alive = false;
        dead.respawnIn = 60.0f;
    }
};

void temporalGapQuiescesThreats() {
    auto owned = std::make_unique<BasicFixture>();
    auto& game = *owned;
    SessionRuntime runtime(std::move(owned));
    auto frame = sample();
    double time = 0.0;
    runtime.step(time, frame);
    runtime.step(time += .01, frame);
    game.addDeadActor();
    auto activeBolt = [&] {
        return std::any_of(game.bolts().begin(), game.bolts().end(), [](const Bolt& b) { return b.active; });
    };
    for (int i = 0; i < 600 && !activeBolt(); ++i) runtime.step(time += .01, frame);
    require(activeBolt(), "fixture must exercise real active attack pressure");
    const auto actors = game.drones();
    const auto score = game.score();
    const auto health = game.health();
    const auto summary = game.summary();
    const auto round = game.practiceRound();
    const auto world = game.basicPlayer().worldFromAuthored;
    game.breakKinematicContinuity(KinematicContinuityBreak::SampleGap);
    require(game.basicPlayer().worldFromAuthored == world, "quiescence must retain the world anchor");
    require(game.drones().size() == actors.size(), "quiescence must not reconstruct the roster");
    for (std::size_t i = 0; i < actors.size(); ++i) {
        const auto& actor = game.drones()[i];
        require(actor.actorLifetime == actors[i].actorLifetime && actor.alive == actors[i].alive &&
                near(actor.anchor, actors[i].anchor), "actor identity/death/anchor must survive gaps");
        require(actor.reservedBolt == AttackScheduleState::kNone && !actor.solidPoseHistoryValid &&
                !actor.solidStepMotionValid, "gap cannot retain unsafe attack/contact history");
        if (actor.alive) require(actor.state == DroneState::Idle, "live attacks must be quiescent");
    }
    for (const auto& bolt : game.bolts()) require(!bolt.active && !bolt.reserved, "gap must cancel bolts/reservations");
    require(game.score() == score && game.health() == health &&
            game.deflections() == summary.deflections && game.hitsTaken() == summary.hitsTaken &&
            game.practiceRound().targetHits == round.targetHits &&
            game.summary().basicDrill.targetActions == summary.basicDrill.targetActions,
            "continuity break must preserve earned results and curriculum");
    runtime.step(time += .4, frame);
    require(!activeBolt() && game.score() == score && game.health() == health,
            "resume grace must prevent immediate stale attack/hit credit");
    require(game.drones().size() == actors.size() && !game.drones().back().alive,
            "resume must not resurrect dead actors");
}

void noCutAcrossMissingInterval() {
    auto owned = std::make_unique<SimpleDojoMode>();
    auto& game = *owned;
    SessionRuntime runtime(std::move(owned));
    auto frame = sample();
    frame.rightControllerPose.position[0] = -1.25f;
    runtime.step(0.0, frame);
    runtime.step(.01, frame);
    require(game.score() == 0, "fixture starts outside the target");
    // The unobserved grip path crosses the left target; neither endpoint does.
    frame.rightControllerPose.position[0] = -.65f;
    runtime.step(.41, frame);
    require(game.score() == 0 && game.practiceTargets()[0].alive && game.practiceTargets()[1].alive,
            "missing interval cannot synthesize a swept cut");
}

class LegacyHookMode : public GameSystem {
public:
    int invalidations = 0;
    const Target* practiceTarget() const override { return nullptr; }
    HudModel hud() const override { return {}; }
    SessionSummary summary() const override { return {}; }
private:
    void tick(double, float, const TrackingFrame&) override {}
    void onKinematicContinuityBreak() override { ++invalidations; }
};

void existingHookCompatibility() {
    LegacyHookMode mode;
    mode.breakKinematicContinuity(KinematicContinuityBreak::SampleGap);
    mode.breakKinematicContinuity(KinematicContinuityBreak::SourceSegment);
    mode.breakKinematicContinuity();
    require(mode.invalidations == 3, "existing no-argument mode hooks must still run for both reasons");
}
}  // namespace

int main() {
    try {
        temporalGapAndSourcePriority();
        temporalGapQuiescesThreats();
        noCutAcrossMissingInterval();
        existingHookCompatibility();
        std::puts("basic_mode_continuity_contract: PASS (4 behavioral cases)");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "basic_mode_continuity_contract: FAIL: %s\n", error.what());
        return 1;
    }
}
