#include <cmath>
#include <cstdio>
#include <limits>

#include "gameplay/CombatGameSystem.h"
#include "app/GameSystemSpecResolver.h"
#include "gameplay/GameSystemFactory.h"
#include "gameplay/combat/SaberBoltContact.h"

namespace {
bool expect(bool value, const char* message) {
    if (!value) std::fprintf(stderr, "FAIL: %s\n", message);
    return value;
}
bool near(float a, float b, float tolerance = 1.0e-4f) {
    return std::fabs(a-b) <= tolerance;
}
mdojo::TrackingFrame frame(float x, int64_t ns) {
    mdojo::TrackingFrame f;
    f.rightControllerTracked = 1;
    f.rightControllerPose.position[0] = x;
    f.sourceTimestampNs = ns;
    return f;
}
}

int main() {
    using namespace mdojo;
    bool ok = true;
    AppOptions strictOptions;
    strictOptions.saberContactMode = SaberContactMode::BladeOnly;
    const auto strictSpec = resolveGameSystemSpec(GameMode::Basic, strictOptions);
    auto strictGame = makeGameSystem(strictSpec);
    ok &= expect(strictSpec.saberContactMode == SaberContactMode::BladeOnly && strictGame != nullptr,
                 "shared semantic factory admits strict contact on either host");
    SaberController controller;
    auto first = frame(0, 1000000000);
    controller.update(0.001f, 0.01f, first);
    ok &= expect(!controller.impactMotion().available(), "first pose is only an anchor");
    auto second = frame(0.1f, 1020000000);
    controller.update(0.001f, 0.01f, second);
    auto motion = controller.impactMotion();
    ok &= expect(motion.available() && near(motion.gripVelocity.x, 5.0f),
                 "velocity uses pose interval, never compressed rules time");
    ok &= expect(motion.timeBasis == SaberMotionTimeBasis::PoseTimestamp,
                 "timestamp basis remains explicit");
    const auto input = buildCombatInput(controller, second, 1.0, 0.001f);
    ok &= expect(input.saberImpactMotionProvided && input.saberImpactMotion.available(),
                 "shared combat adapter carries completed motion evidence");

    second.sourceTimestampNs = 1020000000;
    second.rightControllerPose.position[0] = 0.2f;
    controller.update(0.01f, 0.01f, second);
    ok &= expect(!controller.impactMotion().available() &&
                 controller.impactMotion().gripVelocity == glm::vec3(0),
                 "duplicate pose timestamp cannot retain a previous swing");
    controller.breakKinematicContinuity();
    controller.update(0.01f, 0.01f, frame(0.3f, 1030000000));
    ok &= expect(!controller.impactMotion().available(), "explicit continuity break reanchors motion");
    auto lost = frame(10, 1040000000); lost.rightControllerTracked = 0;
    controller.update(0.01f, 0.01f, lost);
    controller.update(0.01f, 0.01f, frame(10, 1050000000));
    ok &= expect(!controller.impactMotion().available(), "reacquisition is not a swing");

    SaberImpactMotionTracker tracker;
    tracker.observe(0.01f, frame(0, 0));
    tracker.observe(0.02f, frame(0.1f, 0));
    ok &= expect(tracker.motion().available() &&
                 tracker.motion().timeBasis == SaberMotionTimeBasis::Observation &&
                 near(tracker.motion().gripVelocity.x, 5), "absent-clock fallback is explicit");
    tracker.observe(0.0f, frame(0.2f, 0));
    ok &= expect(!tracker.motion().available(), "zero observation time rejects motion");
    tracker.observe(0.01f, frame(20, 0));
    ok &= expect(tracker.motion().status == SaberMotionStatus::ImplausibleMotion,
                 "teleport does not inject energy");
    auto invalid = frame(0, 0); invalid.rightControllerPose.orientation[3] = 0;
    tracker.observe(0.01f, invalid);
    ok &= expect(!tracker.motion().geometryValid, "zero quaternion is not valid geometry");
    tracker.reset();
    tracker.observe(0.01f, frame(0, std::numeric_limits<int64_t>::min()));
    tracker.observe(0.01f, frame(0.01f, std::numeric_limits<int64_t>::max()));
    ok &= expect(!tracker.motion().available(), "extreme clock difference cannot overflow into velocity");

    tracker.reset();
    auto rotated = frame(0, 1000000000);
    tracker.observe(0.01f, rotated);
    const auto q = glm::angleAxis(0.1f, glm::vec3(0,1,0));
    rotated.sourceTimestampNs += 20000000;
    rotated.rightControllerPose.orientation[0] = q.x;
    rotated.rightControllerPose.orientation[1] = q.y;
    rotated.rightControllerPose.orientation[2] = q.z;
    rotated.rightControllerPose.orientation[3] = q.w;
    tracker.observe(0.01f, rotated);
    ok &= expect(tracker.motion().available() && near(tracker.motion().angularVelocity.y, 5),
                 "angular derivative uses world shortest arc");
    const auto tipVelocity = tracker.motion().surfaceVelocity({0,0,-1}, {0,0,0});
    ok &= expect(near(tipVelocity.x, -5), "contact velocity includes angular reach");
    for (float& v : rotated.rightControllerPose.orientation) v = -v;
    rotated.sourceTimestampNs += 20000000;
    tracker.observe(0.02f, rotated);
    ok &= expect(near(glm::length(tracker.motion().angularVelocity), 0), "quaternion sign flip is not motion");
    rotated.sourceKind = uint8_t(TrackingSourceKind::Desktop);
    rotated.sourceTimestampNs += 20000000;
    tracker.observe(0.02f, rotated);
    ok &= expect(tracker.motion().status == SaberMotionStatus::SourceChanged,
                 "source change cannot connect different clocks");

    SaberGripPose grip;
    SaberContactShape strict;
    strict.mode = SaberContactMode::BladeOnly;
    const auto contact = querySaberBoltContact(grip, grip, {-0.2f,0,-0.6f}, {0.2f,0,-0.6f}, strict);
    ok &= expect(contact.status == SaberContactStatus::Contact && near(contact.timeFraction, 0.395f, 0.001f),
                 "earliest strict side impact agrees with analytic sphere/capsule contact");
    ok &= expect(contact.normalValid && near(contact.normal.x, -1) && near(contact.surfacePoint.x, -0.012f),
                 "contact normal and surface point belong to the blade");
    ok &= expect(glm::length(contact.projectileCenter-contact.bladeCenterlinePoint) <= 0.042f,
                 "strict contact cannot be awarded outside the actual collision volume");
    ok &= expect(!contact.assistedContact && contact.distanceEvaluations <= SaberContactBudget::kMaxEvaluations,
                 "strict contact is bounded and unassisted");
    const auto minimal = querySaberBoltContact(grip, grip, {-0.2f,0,-0.6f}, {0.2f,0,-0.6f});
    ok &= expect(minimal.status == SaberContactStatus::Contact && near(minimal.timeFraction, 0.375f, 0.001f)
                 && minimal.assistedContact, "default is glow plus only two millimeters");
    const auto strictMiss = querySaberBoltContact(grip, grip, {0.047f,-0.1f,-0.6f}, {0.047f,0.1f,-0.6f}, strict);
    const auto minimalCatch = querySaberBoltContact(grip, grip, {0.047f,-0.1f,-0.6f}, {0.047f,0.1f,-0.6f});
    ok &= expect(strictMiss.status == SaberContactStatus::NoContact &&
                 minimalCatch.status == SaberContactStatus::Contact, "strict excludes default forgiveness shell");
    auto turn = grip;
    turn.orientation = glm::angleAxis(1.5707963f, glm::vec3(0,1,0));
    const auto blade = rigidSaberSegmentAt(grip, turn, strict, 0.5f);
    ok &= expect(near(glm::length(blade.tip-blade.base), 0.8f), "rigid rotation never shortens the blade");
    const auto rotationalHit = querySaberBoltContact(grip, turn,
        {-0.6010408f,0,-0.6010408f}, {-0.6010408f,0,-0.6010408f}, strict);
    ok &= expect(rotationalHit.status == SaberContactStatus::Contact &&
                 near(rotationalHit.timeFraction, 0.4685f, 0.001f),
                 "rotational arc detects a contact that endpoint chords cannot represent");
    auto overlap = querySaberBoltContact(grip, grip, {0,0,-0.6f}, {0,0,-0.6f}, strict);
    ok &= expect(overlap.status == SaberContactStatus::InitialOverlap && !overlap.normalValid,
                 "ambiguous overlap does not invent a normal");
    const auto outsideTolerance = querySaberBoltContact(grip, grip, {0.04205f,0,-0.6f},
                                                       {0.04205f,0,-0.6f}, strict);
    ok &= expect(outsideTolerance.status == SaberContactStatus::NoContact,
                 "strict stationary near miss gets no numerical forgiveness");
    const auto handleMiss = querySaberBoltContact(grip, grip, {-0.2f,0,-0.1f}, {0.2f,0,-0.1f}, strict);
    ok &= expect(handleMiss.status == SaberContactStatus::NoContact, "non-damaging handle is excluded");
    SaberImpactMotion anchor;
    anchor.geometryValid = true;
    anchor.status = SaberMotionStatus::Anchored;
    const auto unswept = querySaberBoltContact(anchor, {-0.2f,0,-0.6f}, {0.2f,0,-0.6f}, strict);
    ok &= expect(unswept.status == SaberContactStatus::NoContact, "newly observed blade does not occupy past bolt travel");
    strict.bladeLength = std::numeric_limits<float>::quiet_NaN();
    ok &= expect(querySaberBoltContact(grip, grip, {}, {}, strict).status == SaberContactStatus::InvalidInput,
                 "malformed geometry fails explicitly");
    if (!ok) return 1;
    std::puts("saber impact foundation contract ok");
}
