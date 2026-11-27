#include <cstdio>
#include <limits>
#include <string>

#include "gameplay/combat/CombatArena.h"
#include "gameplay/SimpleDojoMode.h"
#include "persistence/CombatSummaryWriter.h"
#include "persistence/AttackExposureWriter.h"

namespace {
using namespace mdojo;
bool require(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "attack_exposure_contract: %s\n", message);
    return condition;
}
CombatArena::Input input(float dt = 0.01f) {
    CombatArena::Input in;
    in.dt = dt;
    in.head = {0.0f, 1.7f, 20.0f};
    return in;
}
// Fixture mutation isolates lifecycle accounting from separately covered solvers.
Bolt& bolt(CombatArena& arena, std::size_t slot) {
    return const_cast<Bolt&>(arena.bolts()[slot]);
}
void readyMarksman(CombatArena& arena, std::uint8_t lane = 4) {
    arena.addDrone(DroneVariant::Marksman, {0.0f, 1.7f, -3.0f}, 0.0f, 0.0f, lane).shootIn = 0.0f;
}
std::size_t launch(CombatArena& arena) {
    (void)arena.update(input());
    (void)arena.update(input(0.5f));
    return arena.attackSchedule().bolt();
}

bool pureLifecycle() {
    AttackExposureState state;
    const auto actor = state.newActorLifetime();
    if (!require(actor == 1 && !state.canBegin(AttackKind::Ranged, 9, actor) &&
                 !state.canBegin(AttackKind::Ranged, 0, 0), "invalid admission was accepted")) return false;
    if (!require(state.canBegin(AttackKind::Ranged, 0, actor), "valid admission rejected")) return false;
    auto first = state.begin(AttackKind::Ranged, 0, actor);
    state.finish(first, AttackEnd::Resolved); // cannot resolve before launch
    if (!require(first.phase == AttackPhase::Charging, "unlaunched ticket resolved")) return false;
    state.finish(first, AttackEnd::Cancelled);
    state.finish(first, AttackEnd::Cancelled);
    if (!require(state.canBegin(AttackKind::Melee, 8, actor), "unassigned melee rejected")) return false;
    auto second = state.begin(AttackKind::Melee, 8, actor);
    state.launch(second);
    state.launch(second);
    state.finish(second, AttackEnd::Resolved);
    state.finish(second, AttackEnd::Cancelled);
    const auto& summary = state.summary();
    return require(first.id == 1 && second.id == 2 && second.actorLifetime == actor &&
                   summary.buckets[0].cancelledBeforeLaunch == 1 &&
                   summary.buckets[17].launched == 1 && summary.buckets[17].resolved == 1 &&
                   summary.buckets[17].cancelledAfterLaunch == 0 && summary.rejectedAdmissions == 2 &&
                   validAttackExposure(summary), "identity, idempotence or conservation failed");
}

bool resetAndTransfer() {
    CombatArena arena;
    arena.setConfig({false, true, 0.1f});
    arena.reserveDrones(1);
    readyMarksman(arena);
    (void)arena.update(input());
    const auto actor = arena.drones()[0].actorLifetime;
    const auto attack = arena.drones()[0].attack.id;
    arena.reset();
    readyMarksman(arena);
    const auto slot = launch(arena);
    if (!require(slot < CombatArena::kMaxBolts, "no reserved launch")) return false;
    const auto& b = arena.bolts()[slot];
    const auto launchedActor = b.attack.actorLifetime;
    if (!require(arena.drones()[0].actorLifetime > actor && b.attack.id > attack &&
                 b.attack.actorLifetime == arena.drones()[0].actorLifetime &&
                 b.attack.phase == AttackPhase::Launched && arena.drones()[0].attack.id == 0,
                 "reset reused identity or ranged launch retained two owners")) return false;
    const auto other = slot == 0 ? 1u : 0u;
    auto& returned = bolt(arena, other);
    returned.active = returned.deflected = true;
    returned.position = arena.drones()[0].position;
    returned.life = 3.0f;
    const auto event = arena.update(input());
    if (!require(event.deflectKills == 1 && arena.bolts()[slot].active &&
                 arena.attackExposure().buckets[4].hostile == 1,
                 "shooter death cancelled launched ownership")) return false;
    arena.quiesceThreats(1.0f);
    arena.quiesceThreats(0.0f);
    const auto& summary = arena.attackExposure();
    if (!require(summary.buckets[4].cancelledBeforeLaunch == 1 &&
                 summary.buckets[4].cancelledAfterLaunch == 1 &&
                 summary.buckets[4].hostile == 0 && validAttackExposure(summary),
                 "reset/quiescence cancellation was duplicated or lost")) return false;
    arena.setConfig({true, true, 0.1f});
    (void)arena.update(input(CombatArena::kDroneRespawnSeconds + 0.1f));
    return require(arena.drones()[0].alive && arena.drones()[0].actorLifetime > launchedActor &&
                   validAttackExposure(arena.attackExposure()), "respawn reused an actor lifetime");
}

bool terminalPaths() {
    for (unsigned path = 0; path < 4; ++path) {
        CombatArena arena;
        arena.setConfig({false, true, 0.1f});
        readyMarksman(arena);
        const auto slot = launch(arena);
        if (!require(slot < CombatArena::kMaxBolts, "no terminal fixture launch")) return false;
        auto in = input();
        if (path == 0) bolt(arena, slot).life = 0.001f;
        if (path == 1) bolt(arena, slot).velocity.x = std::numeric_limits<float>::quiet_NaN();
        if (path == 2) {
            in.offHandGuardActive = true;
            in.offHandGuardPosition = arena.bolts()[slot].position + arena.bolts()[slot].velocity * in.dt;
        }
        if (path == 3) {
            auto& b = bolt(arena, slot);
            b.position = {0.1f, 0.5f, 0.0f};
            b.velocity = {-6.0f, 0.0f, 0.0f};
            in.saberValid = true;
            in.saber = {{0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}};
        }
        const auto events = arena.update(in);
        const auto counts = arena.attackExposure().buckets[4];
        if (!require(counts.hostile == 0 && counts.resolved == (path == 1 ? 0u : 1u) &&
                     counts.cancelledAfterLaunch == (path == 1 ? 1u : 0u) &&
                     (path != 2 || events.offHandBlocks == 1) &&
                     (path != 3 || (events.deflections == 1 && arena.bolts()[slot].active &&
                                   arena.bolts()[slot].attack.phase == AttackPhase::Finished)),
                     "expiry, numerical cancellation, guard or physical return miscounted")) return false;
        arena.quiesceThreats(0.0f);
        arena.reset();
        if (!require(arena.attackExposure().buckets[4].resolved == counts.resolved &&
                     arena.attackExposure().buckets[4].cancelledAfterLaunch == counts.cancelledAfterLaunch &&
                     validAttackExposure(arena.attackExposure()), "terminal receipt resolved twice")) return false;
    }
    return true;
}

bool meleeTimeoutAndTrackingLoss() {
    CombatArena arena;
    arena.setConfig({false, true, 0.1f});
    auto& d = arena.addDrone(DroneVariant::Buzzsaw, {0.0f, 1.7f, -3.0f}, 0.0f);
    d.stateTimer = CombatArena::kLungeIdleMin;
    (void)arena.update(input());
    (void)arena.update(input(0.5f));
    if (!require(arena.attackExposure().buckets[17].hostile == 1, "melee commit lacks ticket")) return false;
    (void)arena.update(input(CombatArena::kLungeTimeout + 0.1f));
    if (!require(arena.attackExposure().buckets[17].resolved == 1 &&
                 validAttackExposure(arena.attackExposure()), "melee timeout lost resolution")) return false;
    arena.reset();
    readyMarksman(arena);
    (void)arena.update(input());
    auto missingHead = input();
    missingHead.headTracked = false;
    (void)arena.update(missingHead);
    return require(arena.attackExposure().buckets[4].cancelledBeforeLaunch == 1 &&
                   validAttackExposure(arena.attackExposure()), "tracking loss lacks cancellation");
}

bool blockAndBearingAttribution() {
    const glm::vec3 right{1, 0, 0}, forward{0, 0, -1};
    const auto front = sampleAttackBearing({0, 0, -3}, {0, 0, 0}, right, forward, true);
    const auto side = sampleAttackBearing({0, 0, -3}, {-4, 0, 0}, right, forward, true);
    const auto rear = sampleAttackBearing({0, 0, 3}, {0, 0, 0}, right, forward, true);
    if (!require(front.valid && front.lane == 4 && side.valid && side.lane == 5 &&
                 rear.valid && rear.lane == 0 &&
                 !sampleAttackBearing({}, {}, right, forward, true).valid &&
                 !sampleAttackBearing({0, 0, -3}, {}, -right, forward, true).valid,
                 "sampled bearing ignored translation, seam or basis validity")) return false;
    AttackExposureState state;
    const auto actor = state.newActorLifetime();
    if (!require(state.bindBlock(1) && state.canBegin(AttackKind::Ranged, 4, actor),
                 "initial exposure block rejected")) return false;
    auto first = state.begin(AttackKind::Ranged, 4, actor, front);
    state.launch(first, side);
    if (!require(!state.bindBlock(2), "active pressure escaped its original block")) return false;
    state.finish(first, AttackEnd::Resolved, AttackResolution::Blade);
    state.closeContinuity(); state.closeContinuity();
    if (!require(state.canBegin(AttackKind::Ranged, 4, actor), "new segment rejected")) return false;
    auto second = state.begin(AttackKind::Ranged, 4, actor);
    state.finish(second, AttackEnd::Cancelled);
    state.closeContinuity();
    if (!require(state.bindBlock(2) && !state.bindBlock(4), "block identity skipped or failed")) return false;
    if (!require(state.canBegin(AttackKind::Melee, 0, actor), "melee block admission rejected")) return false;
    auto third = state.begin(AttackKind::Melee, 0, actor, rear);
    state.launch(third, rear);
    state.finish(third, AttackEnd::Resolved, AttackResolution::Miss);
    const auto& s = state.summary();
    const auto& block = s.blocks[0];
    bool fit = false;
    const auto json = attackExposureJson(s, fit);
    if (!require(first.blockIndex == 1 && second.continuity == 2 && third.blockIndex == 2 &&
                 third.continuity == 3 && block.segmentCount == 2 && block.warningBearings[4] == 1 &&
                 block.warningBearings[8] == 1 && block.commitBearings[5] == 1 &&
                 block.resolutions[1] == 1 && s.blocks[1].resolutions[4] == 1 &&
                 validAttackExposure(s) && completeAttackBlockAttribution(s) && fit &&
                 json.find("\"segmentCount\":2") != std::string::npos,
                 "block, continuity, sample or outcome attribution failed")) return false;
    auto malformed = s;
    malformed.blocks[0].warningBearings[4] = 0;
    return require(!validAttackExposure(malformed), "missing warning histogram accepted");
}

bool basicBlockJoin() {
    SimpleDojoMode game;
    TrackingFrame f;
    f.headsetTracked = f.rightControllerTracked = 1;
    f.headsetPose.position[1] = 1.7f;
    f.headsetPose.orientation[3] = f.rightControllerPose.orientation[3] = 1.0f;
    game.update(0.01, 0.01f, 0.01f, f);
    BasicTrainingPolicy policy;
    policy.coverage = BasicCoverage::Half180;
    if (!require(game.requestBasicTraining(policy) == BasicTrainingRequest::Queued,
                 "Basic selection was not queued")) return false;
    game.update(0.02, 0.01f, 0.01f, f);
    game.breakKinematicContinuity();
    game.update(0.03, 0.01f, 0.01f, f);
    auto summary = game.summary();
    bool fit = false;
    (void)combatSummaryJson(summary, &fit);
    if (!require(summary.basicTraining.blockCount == 2 && summary.attackExposure.blockCount == 2 &&
                 summary.attackExposure.lastContinuity == 0 && fit,
                 "Basic join or empty-continuity semantics diverged")) return false;
    summary.attackExposure.blockCount = 1;
    return require(combatSummaryJson(summary, &fit).empty() && !fit,
                   "mismatched Basic/exposure blocks serialized");
}

bool boundedWriter() {
    AttackExposureSummary s;
    s.available = true;
    s.lastContinuity = 1;
    s.lastActorLifetime = std::numeric_limits<std::uint64_t>::max();
    s.rejectedAdmissions = std::numeric_limits<std::uint32_t>::max();
    for (auto& b : s.buckets) {
        b.admitted = b.launched = b.resolved = std::numeric_limits<std::uint32_t>::max();
        s.lastAttackId += b.admitted;
    }
    bool ok = false;
    const auto json = attackExposureJson(s, ok);
    if (!require(ok && json.find("18446744073709551615") != std::string::npos &&
                 json.find("\"authoredLane\":8") != std::string::npos,
                 "full-width receipt did not fit bounded chunks")) return false;
    s.buckets[0].charging = 1; // malformed conservation, widened arithmetic
    if (!require(attackExposureJson(s, ok).empty() && !ok, "malformed receipt serialized")) return false;
    s = {};
    return require(!attackExposureJson(s, ok).empty() && ok,
                   "non-combat unavailable receipt rejected");
}
} // namespace

int main() {
    return pureLifecycle() && resetAndTransfer() && terminalPaths() &&
        meleeTimeoutAndTrackingLoss() && blockAndBearingAttribution() && basicBlockJoin() && boundedWriter() ? 0 : 1;
}
