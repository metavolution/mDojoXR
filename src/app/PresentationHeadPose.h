#pragma once

// PresentationHeadPose — a presentation-only continuity boundary for headset
// tracking. Recorder and gameplay consume each raw TrackingFrame, including
// invalid samples; camera and spatial audio instead need a stable reference
// during a short headset dropout. This cache preserves the last *trusted*
// location and never writes back into tracking truth.

#include <cmath>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "tracking/TrackingFrame.h"
#include "tracking/TrackingPoseMath.h"

namespace mdojo {

class PresentationHeadPose {
public:
    // A new source/acquisition origin invalidates the old cached pose. Ordinary
    // sample gaps and brief tracking loss keep it; callers own that distinction.
    void reset() noexcept {
        m_lastTrustedPosition = glm::vec3(0.0f, 1.70f, 0.0f);
        m_lastTrustedRotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    }

    // The neutral standing height is used before the first valid sample of a segment.
    // It matches the desktop/mock source's authored standing height, so an
    // initially untracked headset cannot place the camera or listener at the
    // TrackingFrame's zero-initialized origin.
    const glm::vec3& observe(const TrackingFrame& frame) {
        if (frame.headsetTracked != 0) {
            const glm::vec3 position = posePosition(frame.headsetPose);
            const glm::quat rotation = poseRotation(frame.headsetPose);
            const float length2 = glm::dot(rotation, rotation);
            if (std::isfinite(position.x) && std::isfinite(position.y) &&
                std::isfinite(position.z) && std::isfinite(length2) &&
                length2 > 1.0e-8f) {
                // Publish a complete pose together; never combine a new head
                // position with an old rotation after rejecting one component.
                m_lastTrustedPosition = position;
                m_lastTrustedRotation = rotation / std::sqrt(length2);
            }
        }
        return m_lastTrustedPosition;
    }

    // Presentation-only orientation paired with the trusted listener/camera
    // position. A headset dropout therefore cannot snap spatial audio back to
    // world axes while the visible presentation continues from cached pose.
    const glm::quat& rotation() const noexcept { return m_lastTrustedRotation; }

private:
    glm::vec3 m_lastTrustedPosition{0.0f, 1.70f, 0.0f};
    glm::quat m_lastTrustedRotation{1.0f, 0.0f, 0.0f, 0.0f};
};

}  // namespace mdojo
