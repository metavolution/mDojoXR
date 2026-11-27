#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include "gameplay/SimpleDojoMode.h"

int main() {
    using namespace mdojo;
    TrackingFrame raw{};
    raw.headsetTracked = raw.leftControllerTracked = raw.rightControllerTracked = 1;
    raw.headsetPose.position[0] = 2; raw.headsetPose.position[1] = 1.7f;
    raw.rightControllerPose.position[0] = 2.4f;
    raw.rightControllerPose.position[1] = 1.3f;
    auto require = [](bool good, const char* why) {
        if (!good) std::fprintf(stderr, "FAIL: %s\n", why);
        return good;
    };
    PlayerTurn turn;
    raw.rightController.thumbstickX = 0.19f;
    if (!require(!turn.observe(raw, 1.0f/72), "dead zone")) return 1;
    raw.rightController.thumbstickX = 1;
    const auto saved = raw;
    for (int i=0;i<72;++i) turn.observe(raw, 1.0f/72);
    const auto derived = trackingInPlayerWorld(raw, turn.worldFromTracking);
    const auto forward = poseRotation(derived.headsetPose) * glm::vec3(0,0,-1);
    if (!require(std::abs(forward.x - 1.0f)<0.0001f && std::abs(forward.z)<0.0001f, "right turns 90 degrees in one second") ||
        !require(glm::length(posePosition(derived.headsetPose)-posePosition(raw.headsetPose))<0.0001f, "head pivot must not translate") ||
        !require(std::abs(glm::length(posePosition(derived.rightControllerPose)-posePosition(derived.headsetPose))-
          glm::length(posePosition(raw.rightControllerPose)-posePosition(raw.headsetPose)))<0.0001f, "hand reach stays rigid") ||
        !require(std::memcmp(&saved,&raw,sizeof(raw))==0, "canonical input remains untouched")) return 1;
    raw.rightController.thumbstickX=-1;
    for (int i=0;i<72;++i) turn.observe(raw, 1.0f/72);
    if (!require(glm::length(glm::vec3(turn.worldFromTracking*glm::vec4(0,0,-1,0))-glm::vec3(0,0,-1))<0.0001f,"opposite turns cancel")) return 1;
    raw.rightController.thumbstickX=std::numeric_limits<float>::quiet_NaN();
    if (!require(!turn.observe(raw, .01f), "reject invalid stick")) return 1;
    raw.rightController.thumbstickX=1; raw.rightControllerTracked=0;
    if (!require(!turn.observe(raw, .01f), "untracked hand cannot turn")) return 1;
    raw.rightControllerTracked=1; raw.sourceKind=static_cast<uint8_t>(TrackingSourceKind::MockSaber);
    if (!require(!turn.observe(raw,.01f), "synthetic source cannot turn")) return 1;
    raw.sourceKind=static_cast<uint8_t>(TrackingSourceKind::LiveXR);
    turn.reset();
    if (!require(turn.observe(raw, 10.0f), "bounded stall admits turn") ||
        !require(std::abs(glm::vec3(turn.worldFromTracking*glm::vec4(0,0,-1,0)).x - std::sin(1.570796327f*.05f))<.0001f,"stall cannot cause large turn")) return 1;
    SimpleDojoMode game;
    raw.rightController.thumbstickX=0;
    game.update(0,.01f,.01f,raw);
    const auto targetBefore=game.practiceTargets()[0].position;
    raw.rightController.thumbstickX=1;
    for(int i=0;i<72;++i) game.update((i+1)/72.0,1.0f/72,1.0f/72,raw);
    if (!require(glm::length(game.practiceTargets()[0].position-targetBefore)<.0001f,"turning does not drag targets") ||
        !require(glm::vec3(game.worldFromTracking()*glm::vec4(0,0,-1,0)).x>.70f,"rules publish same navigation as eye rendering")) return 1;
    game.breakKinematicContinuity();
    if (!require(game.worldFromTracking()==glm::mat4(1.0f),"source boundary resets navigation")) return 1;
    PlayerTurn fast;
    raw.rightController.thumbstickX = .2f;
    if (!require(!fast.observe(raw, 1.f/72), "fast turn retains dead zone")) return 1;
    for (float stick : {1.f, -1.f, .6f}) {
        fast.reset(); // Changing source retains the global turn rate.
        raw.rightController.thumbstickX = stick;
        for (int i = 0; i < 72; ++i) fast.observe(raw, 1.f/72);
        const auto projected = trackingInPlayerWorld(raw, fast.worldFromTracking);
        const auto direction = poseRotation(projected.headsetPose) * glm::vec3(0,0,-1);
        const float expectedX = stick == 1.f ? 1.f : stick == -1.f ? -1.f : .70710678f;
        if (!require(std::abs(direction.x - expectedX) < .0001f, "90 deg/s full stick, proportional half stick") ||
            !require(glm::length(posePosition(projected.headsetPose) - posePosition(raw.headsetPose)) < .0001f,
                     "fast turn retains head pivot")) return 1;
    }
    std::puts("player smooth turn contract ok");
}
