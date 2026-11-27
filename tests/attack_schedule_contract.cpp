#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <limits>

#include "gameplay/combat/CombatArena.h"

namespace {
using namespace mdojo;

bool require(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "attack_schedule_contract: %s\n", message);
    return condition;
}

CombatArena::Input input(float dt = 0.01f) {
    CombatArena::Input in;
    in.dt = dt;
    in.head = {0.0f, 1.7f, 20.0f};
    return in;
}

void addReadyMarksmen(CombatArena& arena, std::size_t count) {
    arena.reserveDrones(count);
    for (std::size_t i = 0; i < count; ++i) {
        auto& d = arena.addDrone(DroneVariant::Marksman,
                                {static_cast<float>(i) * 2.0f, 1.7f, -3.0f}, 0.0f, 0.0f);
        d.shootIn = 0.0f;
    }
}

// Direct state injection is fixture-only. Runtime consumers retain const views.
Bolt& bolt(CombatArena& arena, std::size_t slot) {
    return const_cast<Bolt&>(arena.bolts()[slot]);
}

bool reservationLifetime() {
    AttackScheduleState s;
    if (!require(s.admit(2, 4, 5) && s.cursor(4) == 3 && !s.ready(),
                 "admission did not retain a fair cursor/reservation")) return false;
    if (!require(!s.admit(3, 4, 6) && !s.launch(1, 5) && s.launch(2, 5),
                 "ownership admitted duplicate/mismatched grants")) return false;
    s.releaseActor(2, 0.1f);
    s.releaseBolt(4, 0.1f);
    s.advance(100.0f);
    if (!require(s.launched() && s.actor() == 2 && !s.ready(),
                 "shooter death/wrong slot/time released a live projectile")) return false;
    s.releaseBolt(5, 0.1f);
    s.releaseBolt(5, 9.0f);
    if (!require(std::abs(s.delay() - 0.1f) < 1.0e-6f,
                 "duplicate resolution rewrote cooldown")) return false;
    s.advance(std::numeric_limits<float>::quiet_NaN());
    s.quiesce(0.05f);
    if (!require(s.delay() >= 0.1f && s.cursor(4) == 3,
                 "quiescence shortened grace or erased fair order")) return false;
    s.advance(0.2f);
    if (!require(s.admit(3, 4) && s.cursor(4) == 0,
                 "cursor failed to wrap through the last actor")) return false;
    s.releaseActor(3, 0.0f);
    return require(s.ready() && !s.admit(4, 4), "invalid actor entered the schedule");
}

bool arenaFairnessAndPressure() {
    CombatArena arena;
    arena.setConfig({false, true, 0.1f});
    addReadyMarksmen(arena, 4);
    auto in = input();
    for (std::size_t expected = 0; expected < 8; ++expected) {
        for (const auto& read : arena.drones()) const_cast<Drone&>(read).shootIn = 0.0f;
        (void)arena.update(in);
        const auto& schedule = arena.attackSchedule();
        if (!require(schedule.actor() == expected % 4 && !schedule.launched(),
                     "continuously ready roster starved or skipped fair order")) return false;
        const auto slot = schedule.bolt();
        if (!require(slot < CombatArena::kMaxBolts && arena.bolts()[slot].reserved &&
                     !arena.bolts()[slot].active &&
                     arena.drones()[expected % 4].stateTimer == 0.0f,
                     "new charge lacks capacity or consumed preceding interval")) return false;
        in.dt = 0.5f;
        (void)arena.update(in);
        if (!require(schedule.launched() && arena.bolts()[slot].active &&
                     !arena.bolts()[slot].reserved,
                     "launch did not transfer reservation to the hostile bolt")) return false;
        in.dt = 0.01f;
        (void)arena.update(in);
        std::size_t hostile = 0, tells = 0;
        for (const auto& b : arena.bolts()) hostile += b.active && !b.deflected;
        for (const auto& d : arena.drones()) tells += d.state == DroneState::Telegraph;
        if (!require(hostile == 1 && tells == 0 && schedule.launched(),
                     "fire released pressure and overlapped another threat")) return false;
        bolt(arena, slot).life = 0.001f;
        (void)arena.update(in);
        if (!require(!schedule.launched() && schedule.delay() > 0.0f,
                     "expiry did not release exactly once into cooldown")) return false;
        in.dt = 0.2f; // next iteration ends this cooldown before admission
    }
    return true;
}

bool shooterDeathAndTrackingCancellation() {
    CombatArena arena;
    arena.setConfig({false, true, 0.1f});
    addReadyMarksmen(arena, 2);
    auto in = input();
    (void)arena.update(in);
    in.dt = 0.5f;
    (void)arena.update(in);
    const auto slot = arena.attackSchedule().bolt();
    const auto returnedSlot = slot == 0 ? 1u : 0u;
    auto& returned = bolt(arena, returnedSlot);
    returned = {};
    returned.position = arena.drones()[0].position;
    returned.active = returned.deflected = true;
    returned.life = 3.0f;
    in.dt = 0.01f;
    const auto ev = arena.update(in);
    if (!require(ev.deflectKills == 1 && !arena.drones()[0].alive &&
                 arena.attackSchedule().launched() && arena.bolts()[slot].active,
                 "returned-shot shooter death erased surviving hostile pressure")) return false;
    arena.quiesceThreats(1.25f);
    in.headTracked = false;
    (void)arena.update(in);
    if (!require(arena.attackSchedule().delay() >= 1.25f && arena.cues().empty(),
                 "dropout shortened grace or published a stale cue")) return false;
    for (const auto& b : arena.bolts()) {
        if (!require(!b.active && !b.reserved, "quiescence leaked projectile capacity")) return false;
    }
    return true;
}

bool fullPoolAndIndependentReservations() {
    CombatArena arena;
    arena.setConfig({false, true, 0.1f});
    addReadyMarksmen(arena, 1);
    for (std::size_t i = 0; i < CombatArena::kMaxBolts; ++i) {
        auto& b = bolt(arena, i);
        b.active = b.deflected = true;
        b.position = {100.0f, 100.0f, 100.0f};
        b.life = 100.0f;
    }
    auto in = input();
    (void)arena.update(in);
    if (!require(arena.attackSchedule().ready() && arena.cues().empty(),
                 "full pool admitted a charge without launch capacity")) return false;
    bolt(arena, 7).active = false;
    (void)arena.update(in);
    if (!require(arena.attackSchedule().bolt() == 7 && arena.bolts()[7].reserved,
                 "freed slot was not reserved at charge admission")) return false;
    in.dt = 0.5f;
    (void)arena.update(in);
    if (!require(arena.bolts()[7].active && arena.attackSchedule().launched(),
                 "reserved launch failed despite full remaining pool")) return false;

    CombatArena independent;
    addReadyMarksmen(independent, CombatArena::kMaxBolts + 1);
    (void)independent.update(input());
    std::size_t reservations = 0, tells = 0;
    for (const auto& b : independent.bolts()) reservations += b.reserved;
    for (const auto& d : independent.drones()) tells += d.state == DroneState::Telegraph;
    return require(reservations == CombatArena::kMaxBolts && tells == reservations,
                   "independent attackers reused a slot or exceeded capacity");
}

bool guardAndReturnEndHostility() {
    for (const bool returnFixture : {false, true}) {
        CombatArena arena;
        arena.setConfig({false, true, 0.1f});
        addReadyMarksmen(arena, 2);
        auto in = input();
        (void)arena.update(in);
        in.dt = 0.5f;
        (void)arena.update(in);
        const auto slot = arena.attackSchedule().bolt();
        in.dt = 0.01f;
        if (returnFixture) {
            // Inject a completed physical return to isolate reservation lifetime
            // from the separately covered contact/impulse solver.
            bolt(arena, slot).deflected = true;
            bolt(arena, slot).position = {100.0f, 100.0f, 100.0f};
        } else {
            in.offHandGuardActive = true;
            in.offHandGuardPosition = arena.bolts()[slot].position +
                                      arena.bolts()[slot].velocity * in.dt;
        }
        const auto ev = arena.update(in);
        if (!require(!arena.attackSchedule().launched() && arena.attackSchedule().delay() > 0.0f &&
                     (returnFixture ? arena.bolts()[slot].active : ev.offHandBlocks == 1),
                     "guard/return did not end hostility while preserving returned flight")) return false;
    }
    return true;
}

bool variantsShareFairAdmission() {
    CombatArena arena;
    arena.setConfig({false, true, 0.1f});
    arena.reserveDrones(3);
    arena.addDrone(DroneVariant::Marksman, {0.0f, 1.7f, -3.0f}, 0.0f, 0.0f).shootIn = 0.0f;
    arena.addDrone(DroneVariant::Buzzsaw, {2.0f, 1.7f, -3.0f}, 0.0f).stateTimer = CombatArena::kLungeIdleMin;
    arena.addDrone(DroneVariant::Marksman, {4.0f, 1.7f, -3.0f}, 0.0f, 0.0f).shootIn = 0.0f;
    auto in = input();
    (void)arena.update(in);
    if (!require(arena.attackSchedule().actor() == 0, "first ready marksman was not admitted")) return false;
    arena.quiesceThreats(0.0f);
    in.dt = 0.5f;
    (void)arena.update(in);
    if (!require(arena.attackSchedule().actor() == 1 &&
                 arena.attackSchedule().bolt() == AttackScheduleState::kNone &&
                 arena.drones()[1].state == DroneState::Telegraph,
                 "melee variant did not share the same fair cursor")) return false;
    arena.quiesceThreats(0.0f);
    (void)arena.update(in);
    return require(arena.attackSchedule().actor() == 2,
                   "cancelled melee reservation reset fairness to the first actor");
}
} // namespace

int main() {
    return reservationLifetime() && arenaFairnessAndPressure() &&
        shooterDeathAndTrackingCancellation() && fullPoolAndIndependentReservations() &&
        guardAndReturnEndHostility() && variantsShareFairAdmission() ? 0 : 1;
}
