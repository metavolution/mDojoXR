#pragma once

// Small coordinate conversions owned by the tracking boundary. Keeping these
// helpers here lets analytics, gameplay, audio, and presentation consume a
// TrackingPose without importing an unrelated gameplay concept such as a
// saber. TrackingPose stores quaternions as x/y/z/w; GLM constructs them as
// w/x/y/z, so this conversion is deliberately named and centralized.

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "tracking/TrackingFrame.h"

namespace mdojo {

inline glm::quat poseRotation(const TrackingPose& pose) {
    return glm::quat(pose.orientation[3], pose.orientation[0],
                     pose.orientation[1], pose.orientation[2]);
}

inline glm::vec3 posePosition(const TrackingPose& pose) {
    return glm::vec3(pose.position[0], pose.position[1], pose.position[2]);
}

}  // namespace mdojo
