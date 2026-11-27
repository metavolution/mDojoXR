#pragma once

// Shared, recorder-truth body predicates. These live beside TrackingFrame so
// capture sources, analytics, and rules use one physical vocabulary without
// making tracking depend on gameplay or rendering.

#include <cmath>

#include <glm/glm.hpp>

#include "tracking/TrackingFrame.h"

namespace mdojo::BodyPosture {

// A raised off-hand sits no more than this distance below the tracked head.
// It is deliberately a pose threshold, not a block result: CombatArena
// remains authoritative for collision and scoring.
constexpr float kOffHandGuardRaiseBandM = 0.55f;

// One practical supporting-hand station, expressed in the headset's level
// local frame. It clears the guard threshold by a small margin while staying
// below the face. Desktop input and presentation share it so a visible cue
// always points at a rules-recognized posture.
constexpr glm::vec3 kOffHandGuardStationLocal{-0.38f, -0.50f, -0.40f};

// Heading of the headset's forward vector on the ground plane. Keeping this
// at the tracking boundary means every body-relative consumer can agree on
// what "left", "right", and "forward" mean. Pitch and roll are ignored:
// looking down must not rotate a lateral reach into a forward one.
inline float headYawRadians(const TrackingPose& pose) {
    const float x = pose.orientation[0], y = pose.orientation[1];
    const float z = pose.orientation[2], w = pose.orientation[3];
    const float forwardX = -(2.0f * (x * z + w * y));
    const float forwardZ = -(1.0f - 2.0f * (x * x + y * y));
    if (std::fabs(forwardX) < 1.0e-9f && std::fabs(forwardZ) < 1.0e-9f) return 0.0f;
    return std::atan2(forwardX, -forwardZ);
}

// Offset from `headPose` into a frame whose -Z direction is where the player
// faces. R_y(+yaw) maps a world-space facing vector onto that local -Z axis.
inline glm::vec3 headRelativeOffset(const TrackingPose& headPose,
                                    const TrackingPose& pointPose) {
    const float yaw = headYawRadians(headPose);
    const float c = std::cos(yaw);
    const float s = std::sin(yaw);
    const float dx = pointPose.position[0] - headPose.position[0];
    const float dy = pointPose.position[1] - headPose.position[1];
    const float dz = pointPose.position[2] - headPose.position[2];
    return {c * dx + s * dz, dy, -s * dx + c * dz};
}

// Inverse of headRelativeOffset for a level body-local point. This is R_y(-yaw)
// followed by head translation; pitch/roll never tilt a training station.
inline glm::vec3 headRelativePosition(const TrackingPose& headPose,
                                      const glm::vec3& local) {
    const float yaw = headYawRadians(headPose);
    const float c = std::cos(yaw);
    const float s = std::sin(yaw);
    return {headPose.position[0] + c * local.x - s * local.z,
            headPose.position[1] + local.y,
            headPose.position[2] + s * local.x + c * local.z};
}

inline glm::vec3 offHandGuardStationPosition(const TrackingPose& headPose) {
    return headRelativePosition(headPose, kOffHandGuardStationLocal);
}

inline bool offHandGuardRaised(const TrackingFrame& frame) {
    return frame.headsetTracked && frame.leftControllerTracked &&
        (frame.leftControllerPose.position[1] - frame.headsetPose.position[1]) >=
            -kOffHandGuardRaiseBandM;
}

}  // namespace mdojo::BodyPosture
