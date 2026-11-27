#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

#include "gameplay/combat/CombatArena.h"

namespace {
using namespace mdojo;
bool ok = true;
void expect(bool condition, const char* message) {
    if (!condition) { ok = false; std::fprintf(stderr, "FAIL: %s\n", message); }
}
void require(bool condition, const char* message) {
    expect(condition, message);
    if (!condition) std::exit(EXIT_FAILURE);
}
bool near(float a, float b, float epsilon = 0.0005f) { return std::abs(a - b) < epsilon; }
bool near(glm::vec3 a, glm::vec3 b, float epsilon = 0.001f) { return glm::length(a-b) < epsilon; }

void checkImpulseLaw() {
    const glm::vec3 n(1, 0, 0);
    const auto elastic = solveSaberImpact({-5, 3, 0}, {}, n, 1.0f);
    expect(elastic.status == SaberResponseStatus::Applied && near(elastic.velocity, {5, 3, 0}),
           "stationary elastic reflection must preserve tangent and reverse normal");
    expect(near(elastic.incomingEnergyJ, elastic.outgoingEnergyJ), "elastic energy changed");
    const auto lossy = solveSaberImpact({-5, 3, 0}, {}, n);
    expect(near(lossy.velocity, {4.75f, 3, 0}), "restitution must affect only normal velocity");
    const auto moving = solveSaberImpact({-5, 0, 0}, {2, 0, 0}, n);
    expect(near(moving.velocity.x, 8.65f) && near(moving.impulseMagnitudeNs, 0.1365f),
           "moving surface must transfer the analytic impulse");
    expect(near(moving.outgoingEnergyJ, 0.3741125f), "virtual outgoing energy is not 1/2*m*v^2");
    const auto heavier = solveSaberImpact({-5, 0, 0}, {2, 0, 0}, n, 0.95f, 0.02f);
    expect(near(heavier.velocity, moving.velocity) &&
           near(heavier.impulseMagnitudeNs, 2*moving.impulseMagnitudeNs),
           "virtual mass must scale impulse, not reflected velocity");
    const auto boostedFrame = solveSaberImpact({-4, 2, 3}, {3, 2, 3}, n);
    expect(near(boostedFrame.velocity, moving.velocity + glm::vec3(1,2,3)),
           "response must be invariant to a common velocity-frame translation");
    expect(solveSaberImpact({5,0,0}, {}, n).status == SaberResponseStatus::NoImpulse,
           "separating contact must not receive an impulse");
    expect(solveSaberImpact({0,5,0}, {}, n).status == SaberResponseStatus::NoImpulse,
           "tangent contact must not be rewarded as an impact");
    expect(solveSaberImpact({-5,0,0}, {}, {}).status == SaberResponseStatus::InvalidInput,
           "ambiguous normal must not invent a reflection plane");
    expect(solveSaberImpact({-5,0,0}, {}, n, 1.2f).status == SaberResponseStatus::InvalidInput,
           "invalid material must be rejected");
    expect(solveSaberImpact({std::numeric_limits<float>::infinity(),0,0}, {}, n).status ==
           SaberResponseStatus::InvalidInput, "nonfinite velocity admitted");
}

void checkTravelEntries() {
    const auto sphere = queryProjectileSphereTravel({-2,0,0}, {2,0,0}, {}, {}, 0.5f);
    expect(sphere.valid && sphere.hit && near(sphere.fraction, 0.375f), "sphere entry time incorrect");
    const auto moving = queryProjectileSphereTravel({-2,0,0}, {2,0,0}, {}, {1,0,0}, 0.5f);
    expect(moving.hit && near(moving.fraction, 0.5f), "moving target relative entry incorrect");
    const SaberSegment capsule{{0,-1,0},{0,1,0}};
    expect(near(queryProjectileCapsuleTravel({-2,0,0},{2,0,0},capsule,0.5f).fraction,0.375f),
           "capsule cylinder entry incorrect");
    expect(near(queryProjectileCapsuleTravel({0,3,0},{0,0,0},capsule,0.5f).fraction,0.5f),
           "capsule tip entry incorrect");
    expect(queryProjectileCapsuleTravel({-2,0.5f,0},{2,0.5f,0},SaberSegment{},0.5f).hit,
           "sphere tangent must be contact");
    expect(!queryProjectileCapsuleTravel({-2,1.6f,0},{2,1.6f,0},capsule,0.5f).hit,
           "capsule must not become an infinite cylinder");
}

struct Fixture {
    CombatArena arena;
    CombatArena::Input in;
    std::size_t slot = AttackScheduleState::kNone;
    Fixture(glm::vec3 origin = {}, glm::vec3 head = {0,0,5}) {
        auto& drone = arena.addDrone(DroneVariant::Marksman, origin, 0, 0);
        drone.shootIn = 0.0f;
        in.head = head;
        in.dt = 0.1f;
        // Exercise the real admission seam: charging must own a reserved slot
        // and attack ticket before updateMarksman can publish a projectile.
        arena.update(in);
        slot = drone.reservedBolt;
        require(drone.state == DroneState::Telegraph && drone.attack.id != 0 &&
                slot < arena.bolts().size() && arena.bolts()[slot].reserved &&
                !arena.bolts()[slot].active,
                "fixture failed to admit a reserved marksman attack");
        const auto attackId = drone.attack.id;
        in.dt = CombatArena::kMarksmanTelegraph;
        arena.update(in);
        require(bolt().active && !bolt().reserved && bolt().attack.id == attackId &&
                drone.attack.id == 0 && drone.reservedBolt == AttackScheduleState::kNone,
                "fixture failed to transfer the admitted attack to one active bolt");
        require(near(bolt().position, origin) && near(bolt().life, CombatArena::kBoltLifeSeconds) &&
                bolt().kineticEnergyValid,
               "new shot travelled or aged before its origin existed");
        in.dt = 0.1f;
        // Suppress later launches with actor cadence, not tracking loss: loss
        // of the tracked head deliberately clears threats in the real arena.
        drone.shootIn = std::numeric_limits<float>::max();
    }
    const Bolt& bolt() const { return arena.bolts()[slot]; }
    void placeBlade(glm::vec3 contactPoint, glm::vec3 outwardNormal) {
        const glm::vec3 axisPoint = contactPoint - outwardNormal * 0.05f;
        const SaberGripPose pose{axisPoint - glm::vec3(0,0.65f,0),
            glm::angleAxis(glm::half_pi<float>(), glm::vec3(1,0,0))};
        in.saberValid = true;
        in.saberImpactMotionProvided = true;
        in.saberImpactMotion = {};
        in.saberImpactMotion.previous = in.saberImpactMotion.current = pose;
        in.saberImpactMotion.status = SaberMotionStatus::Available;
        in.saberImpactMotion.geometryValid = true;
        in.saberImpactMotion.poseDeltaSeconds = in.dt;
    }
};

void checkFreeFlightAndAnyDroneHit() {
    Fixture f;
    const glm::vec3 incoming = f.bolt().velocity;
    const glm::vec3 impact = f.bolt().position + incoming * 0.05f;
    const glm::vec3 n = glm::normalize(glm::vec3(-1,0,-1));
    f.placeBlade(impact,n);
    const auto expected = solveSaberImpact(incoming, {}, n);
    const auto event = f.arena.update(f.in);
    expect(event.deflections == 1 && f.bolt().deflected, "physical contact did not publish a deflect");
    expect(near(f.bolt().velocity,expected.velocity), "return velocity is redirected or boosted");
    expect(near(f.bolt().position, impact + n*SaberImpactPolicy::kSeparationM + expected.velocity*0.05f),
           "remaining travel must start at contact time, not the old frame endpoint");
    bool sawEnergy = false;
    for (const auto& cue : f.arena.cues()) if (cue.id == CueId::BoltDeflect) {
        sawEnergy = cue.impactEnergyValid && cue.impactMotionAvailable && near(cue.kineticEnergyJ,expected.outgoingEnergyJ) &&
            near(cue.impactImpulseNs,expected.impulseMagnitudeNs);
    }
    expect(sawEnergy,"completed cue omitted virtual energy/impulse");
    const glm::vec3 before = f.bolt().position;
    f.in.saberValid = false;
    f.arena.update(f.in);
    expect(f.bolt().active && near(f.bolt().position,before+expected.velocity*0.1f) &&
           near(f.bolt().velocity,expected.velocity), "return must fly freely and may miss its shooter");
    auto& other = f.arena.addDrone(DroneVariant::Marksman,
        f.bolt().position + expected.velocity*0.2f,0);
    const auto next = f.arena.update(f.in);
    const auto later = f.arena.update(f.in);
    expect(next.deflectKills+later.deflectKills == 1 && !other.alive && f.arena.drones()[0].alive,
           "freely returned shot must be able to hit a non-shooter");
    expect(f.arena.contactQueryAborts()==0 && f.arena.impactResponseAborts()==0,
           "ordinary free flight produced a numerical abort");
}

void checkExpiryAndUnavailableMotion() {
    Fixture f;
    // Age this shot past the player without disabling tracked-head rules.
    f.in.head.x += 100.0f;
    for (unsigned i=0; i<59; ++i) f.arena.update(f.in);
    f.in.dt = 0.06f;
    f.arena.update(f.in);
    expect(f.bolt().life > 0.03f && f.bolt().life < 0.05f,"fixture did not approach expiry");
    f.in.dt = 0.1f;
    const glm::vec3 v = f.bolt().velocity;
    const glm::vec3 n = -glm::normalize(glm::vec3(v.x,0,v.z));
    f.placeBlade(f.bolt().position+v*0.02f,n);
    const auto event = f.arena.update(f.in);
    expect(event.deflections==1 && !f.bolt().active && near(f.bolt().life,0),
           "contact before expiry must survive a longer rules step");
    Fixture anchor;
    const glm::vec3 a = anchor.bolt().velocity;
    const glm::vec3 normal = -glm::normalize(glm::vec3(a.x,0,a.z));
    anchor.placeBlade(anchor.bolt().position + a*0.1f + normal*0.001f,normal);
    anchor.in.saberImpactMotion.status = SaberMotionStatus::Anchored;
    anchor.in.saberImpactMotion.gripVelocity = {10,10,10}; // unavailable evidence must not leak
    anchor.arena.update(anchor.in);
    expect(anchor.bolt().deflected && near(anchor.bolt().velocity,solveSaberImpact(a,{},normal).velocity),
           "motion-unavailable current contact must use explicitly stationary response");
    for (const auto& cue : anchor.arena.cues()) if (cue.id==CueId::BoltDeflect)
        expect(!cue.impactMotionAvailable,"anchor must not claim measured swing velocity");
}

void checkGuardChronologyAndLatch() {
    Fixture f;
    const glm::vec3 v = f.bolt().velocity;
    f.in.dt = 0.01f;
    f.in.saberImpactMotionProvided = true;
    f.in.saberImpactMotion.status = SaberMotionStatus::Available;
    f.in.offHandGuardActive = true;
    f.in.offHandGuardPosition = f.bolt().position + glm::normalize(v)*0.6f;
    f.arena.update(f.in); // establish guard history while the shot is still outside
    f.in.dt = 0.1f;
    const glm::vec3 n = -glm::normalize(glm::vec3(v.x,0,v.z));
    f.placeBlade(f.bolt().position+v*0.08f,n);
    const auto event = f.arena.update(f.in);
    expect(event.offHandBlocks==1 && event.deflections==0,
           "earlier guard contact must beat a later blade contact");

    Fixture hull({0,1.35f,-3},{0,1.7f,0});
    hull.in.headTracked = true;
    hull.in.saberImpactMotionProvided = true;
    hull.in.saberImpactMotion.status = SaberMotionStatus::Available;
    unsigned hullSteps = 0;
    while (hull.bolt().active && hull.bolt().position.z < -0.55f && hullSteps++ < 30)
        hull.arena.update(hull.in);
    require(hull.bolt().active && hull.bolt().position.z >= -0.55f,
            "fixture did not bring an active bolt near the player hull");
    hull.in.offHandGuardActive = true;
    hull.in.offHandGuardPosition = hull.bolt().position + hull.bolt().velocity*0.14f;
    const auto body = hull.arena.update(hull.in);
    expect(body.playerHits==1 && body.offHandBlocks==0,
           "a later guard endpoint must not erase an earlier player contact");

    Fixture latch;
    const glm::vec3 lv = latch.bolt().velocity;
    const glm::vec3 ln = glm::normalize(glm::vec3(-1,0,-1));
    latch.placeBlade(latch.bolt().position+lv*0.05f,ln);
    latch.arena.update(latch.in);
    const uint32_t count = latch.arena.deflections();
    // Supply current overlap without an observed intervening separation.
    latch.placeBlade(latch.bolt().position,ln);
    latch.arena.update(latch.in);
    expect(latch.arena.deflections()==count,"persistent overlap injected a repeated impulse");
    const glm::vec3 returnV = latch.bolt().velocity;
    const glm::vec3 opposite = -glm::normalize(glm::vec3(returnV.x,0,returnV.z));
    latch.placeBlade(latch.bolt().position+returnV*0.05f,opposite);
    const auto again = latch.arena.update(latch.in);
    expect(again.deflections==1,"a separated later blade recontact must remain eligible");
}

void checkMovingSurfaceInArena() {
    Fixture f;
    const glm::vec3 v = f.bolt().velocity;
    const glm::vec3 n = -glm::normalize(glm::vec3(v.x,0,v.z));
    f.placeBlade(f.bolt().position+v*0.05f,n);
    f.in.saberImpactMotion.previous.position -= n*0.1f;
    f.in.saberImpactMotion.current.position += n*0.1f;
    f.in.saberImpactMotion.gripVelocity = n*2.0f;
    const auto event = f.arena.update(f.in);
    expect(event.deflections==1 && near(f.bolt().velocity,solveSaberImpact(v,n*2.0f,n).velocity),
           "arena response must use admitted surface motion at the contact");
}

void checkTrackingLossClearsAdmittedThreats() {
    Fixture f;
    f.in.headTracked = false;
    const auto event = f.arena.update(f.in);
    expect(!f.bolt().active && !f.bolt().reserved && f.bolt().attack.id == 0,
           "tracking loss must retire an admitted projectile and its ownership");
    expect(event.deflections == 0 && event.playerHits == 0 && event.offHandBlocks == 0 &&
           f.arena.cues().empty(),
           "tracking loss must not fabricate contact events or cues");
    for (const auto& drone : f.arena.drones())
        expect(drone.attack.id == 0 && drone.reservedBolt == AttackScheduleState::kNone,
               "tracking loss retained an attack ticket or reserved slot");
}

} // namespace

int main() {
    checkImpulseLaw(); checkTravelEntries(); checkFreeFlightAndAnyDroneHit();
    checkExpiryAndUnavailableMotion(); checkGuardChronologyAndLatch(); checkMovingSurfaceInArena();
    checkTrackingLossClearsAdmittedThreats();
    if (ok) std::puts("saber physical response contract ok");
    return ok ? 0 : 1;
}
