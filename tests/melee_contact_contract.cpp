#include <cmath>
#include <cstdio>
#include <limits>

#include "gameplay/combat/CombatArena.h"

namespace {
using namespace mdojo;

bool require(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "melee_contact_contract: %s\n", message);
    return condition;
}

MeleeSphereContactInput crossing() {
    MeleeSphereContactInput in;
    in.bodyStart = {-1.0f, 0.0f, -0.68f};
    in.bodyEnd = {1.0f, 0.0f, -0.68f};
    in.previousHead = in.head = {10.0f, 0.0f, 0.0f};
    in.headHistoryValid = true;
    in.bladeValid = in.bladeMotionProvided = true;
    in.bladeMotion.geometryValid = true;
    in.bladeMotion.status = SaberMotionStatus::Available;
    return in;
}

bool chronologyAndGeometry() {
    auto in = crossing();
    auto hit = queryMeleeSphereContact(in);
    if (!require(hit.kind == MeleeContactKind::Blade &&
                 std::abs(hit.timeFraction - 0.3865f) < 0.001f &&
                 hit.blade.distanceEvaluations <= SaberContactBudget::kMaxEvaluations,
                 "continuous crossing missed declared blade/body entry")) return false;
    in.previousHead = in.head = {-0.65f, 0.0f, -0.68f};
    hit = queryMeleeSphereContact(in);
    if (!require(hit.kind == MeleeContactKind::Head &&
                 std::abs(hit.timeFraction - 0.035f) < 0.001f,
                 "later blade contact erased earlier head hit")) return false;
    in.previousHead = in.head = {0.65f, 0.0f, -0.68f};
    if (!require(queryMeleeSphereContact(in).kind == MeleeContactKind::Blade,
                 "earlier blade interception lost to later head contact")) return false;

    in = crossing();
    in.bodyStart = in.bodyEnd = {0.223f, 0.0f, -0.68f};
    hit = queryMeleeSphereContact(in);
    if (!require(hit.kind == MeleeContactKind::Blade && hit.blade.assistedContact,
                 "minimal envelope did not label assisted-only contact")) return false;
    in.mode = SaberContactMode::BladeOnly;
    if (!require(queryMeleeSphereContact(in).kind == MeleeContactKind::None,
                 "strict core accepted glow-only contact")) return false;
    in.bodyStart = in.bodyEnd = {0.25f, 0.0f, -0.68f};
    in.mode = SaberContactMode::MinimalForgiveness;
    return require(queryMeleeSphereContact(in).kind == MeleeContactKind::None,
                   "old oversized melee catch radius still applies");
}

bool continuityAndInterval() {
    auto in = crossing();
    in.bladeMotion.status = SaberMotionStatus::Anchored;
    if (!require(queryMeleeSphereContact(in).kind == MeleeContactKind::None,
                 "newly acquired blade fabricated past crossing")) return false;
    in = crossing();
    in.bladeValid = false;
    in.bodyStart = in.bodyEnd = {0.0f, 0.0f, -0.68f};
    in.previousHead = {0.0f, 1.0f, -0.68f};
    in.head = {0.0f, -1.0f, -0.68f};
    auto hit = queryMeleeSphereContact(in);
    if (!require(hit.kind == MeleeContactKind::Head &&
                 std::abs(hit.timeFraction - 0.36f) < 0.001f,
                 "moving head crossing was reduced to endpoint distance")) return false;
    in.headHistoryValid = false;
    if (!require(queryMeleeSphereContact(in).kind == MeleeContactKind::None,
                 "head reacquisition invented continuous travel")) return false;

    in = crossing();
    in.bladeValid = false;
    in.bodyEnd = {-0.6f, 0.0f, -0.68f};
    in.previousHead = in.head = {-0.4f, 0.0f, -0.68f};
    in.endFraction = 0.2f;
    hit = queryMeleeSphereContact(in);
    if (!require(hit.kind == MeleeContactKind::Head &&
                 std::abs(hit.timeFraction - 0.16f) < 0.001f,
                 "clipped interval lost whole-step contact time")) return false;
    in.bodyEnd.x = std::numeric_limits<float>::quiet_NaN();
    return require(queryMeleeSphereContact(in).kind == MeleeContactKind::InvalidInput,
                   "nonfinite contact input manufactured a result");
}

bool arenaPublicationAndExpiry() {
    CombatArena arena;
    Drone& drone = arena.addDrone(DroneVariant::Buzzsaw, {-1.0f, 0.0f, -0.68f}, 0.0f);
    CombatArena::Input in;
    in.head = {-0.65f, 0.0f, -0.68f};
    in.dt = 0.01f;
    (void)arena.update(in); // admit continuous head predecessor
    drone.position = {-1.0f, 0.0f, -0.68f};
    drone.state = DroneState::Lunging;
    drone.stateTimer = 0.0f;
    drone.lungeVel = {20.0f, 0.0f, 0.0f};
    const auto rigid = crossing();
    in.saberValid = in.saberImpactMotionProvided = true;
    in.saberImpactMotion = rigid.bladeMotion;
    in.dt = 0.1f;
    const auto ev = arena.update(in);
    if (!require(ev.playerHits == 1 && ev.playerHitsLunge == 1 && ev.contactKills == 0 &&
                 arena.hitsTaken() == 1 && drone.meleeContact.kind == MeleeContactKind::Head &&
                 std::abs(drone.position.x + 0.93f) < 0.001f,
                 "arena did not commit the earliest head hit and cumulative count")) return false;
    arena.expirePresentationCues();
    if (!require(drone.meleeContact.kind == MeleeContactKind::None,
                 "paused step retained a previous melee contact")) return false;
    if (!require(arena.update(in).playerHits == 0 && arena.hitsTaken() == 1 &&
                 drone.meleeContact.kind == MeleeContactKind::None,
                 "recovering drone repeated a hit or retained stale contact")) return false;

    arena.quiesceThreats(0.0f);
    in.head = {10.0f, 0.0f, 0.0f};
    (void)arena.update(in);
    drone.position = {-1.0f, 0.0f, -0.68f};
    drone.state = DroneState::Lunging;
    drone.stateTimer = CombatArena::kLungeTimeout - 0.01f;
    drone.lungeVel = {20.0f, 0.0f, 0.0f};
    const auto expired = arena.update(in);
    return require(expired.contactKills == 0 && expired.playerHits == 0 &&
                   drone.state == DroneState::Recovering &&
                   std::abs(drone.position.x + 0.8f) < 0.001f,
                   "expired lunge traveled into a later blade contact");
}
}  // namespace

int main() {
    if (!chronologyAndGeometry() || !continuityAndInterval() || !arenaPublicationAndExpiry()) return 1;
    std::puts("melee_contact_contract: OK");
    return 0;
}
