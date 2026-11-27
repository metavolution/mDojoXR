#pragma once

#include <cmath>
#include <algorithm>
#include <limits>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/quaternion.hpp>
#include "tracking/TrackingPoseMath.h"
#include "gameplay/PlayerTurnPolicy.h"

namespace mdojo {

// ============================================================================
// [EDUCATIONAL: Pivot-Invariant Yaw Navigation in SE(3)]
// ----------------------------------------------------------------------------
// Mathematical Model:
//   Let p_track in R^3 be a physical sensor pose in OpenXR tracking space, and
//   T(psi, t) in SE(3) be the rigid horizontal yaw transform mapping tracking
//   space into dojo world space:
//
//     p_world = R_y(psi) * p_track + t,   where R_y(psi) = [ cos(psi)  0  sin(psi) ]
//                                                          [    0      1     0     ]
//                                                          [-sin(psi)  0  cos(psi) ]
//
//   When the player rotates by delta_psi using the thumbstick while their head
//   is at h_track, rotating around the tracking origin (0,0,0) would swing the
//   player's head along a circle of radius ||h_track||. To rotate strictly
//   about the current head pivot so the head remains stationary in world space:
//
//     R_y(psi_new) * h_track + t_new = R_y(psi_old) * h_track + t_old
//     => t_new = t_old + (R_y(psi_old) - R_y(psi_new)) * h_track
//
// Numerical & Architectural Discipline:
//   1. Scalar state (m_yaw, m_translationX, m_translationZ) is integrated in
//      IEEE-754 double precision, and `(oldCos - nextCos) * head.x` is
//      evaluated directly to avoid catastrophic cancellation.
//   2. The 4x4 float matrix `worldFromTracking` is reconstructed from scratch
//      out of `(cos(nextYaw), sin(nextYaw))` every step; rounded float columns
//      never feed the next step, so scale/shear drift is impossible.
//   3. Navigation is a pure view/gameplay projection: raw `TrackingFrame`
//      recordings and movement analytics remain in physical sensor space.
// ============================================================================
class PlayerTurn {
public:
    // Published projection for existing consumers; scalar state below is the
    // authority. Callers read this value and never accumulate/mutate it.
    glm::mat4 worldFromTracking{1.0f};

    void reset() noexcept {
        m_yaw = m_translationX = m_translationZ = 0.0;
        worldFromTracking = glm::mat4(1.0f);
    }

    bool observe(const TrackingFrame& frame, float dt) {
        const float x = frame.rightController.thumbstickX;
        if (frame.sourceKind != static_cast<std::uint8_t>(TrackingSourceKind::LiveXR) ||
            !frame.headsetTracked || !frame.rightControllerTracked || !std::isfinite(x) ||
            !std::isfinite(dt) || dt <= 0.0f || std::abs(x) <= 0.20f) return false;
        const glm::vec3 head = posePosition(frame.headsetPose);
        if (!std::isfinite(head.x) || !std::isfinite(head.y) || !std::isfinite(head.z)) return false;
        // Remap the dead zone continuously; +X turns clockwise about gravity.
        constexpr double pi = 3.14159265358979323846;
        constexpr double deadZone = double(0.20f);
        const double speed = std::copysign(
            (std::min(double(std::abs(x)), 1.0) - deadZone) / (1.0 - deadZone), double(x));
        const double nextYaw = std::remainder(
            m_yaw - speed * (double(kPlayerTurnMaxDegreesPerSecond) * pi / 180.0) *
                double(std::min(dt, 0.05f)), 2.0 * pi);
        const double oldCos = std::cos(m_yaw), oldSin = std::sin(m_yaw);
        const double nextCos = std::cos(nextYaw), nextSin = std::sin(nextYaw);

        // R_y maps (x,z) to (c*x+s*z, -s*x+c*z). To hold the head
        // stationary: R_new*h + t_new = R_old*h + t_old. Evaluate the
        // difference directly to avoid subtracting two translated world heads.
        const double nextX = m_translationX +
            (oldCos - nextCos) * double(head.x) + (oldSin - nextSin) * double(head.z);
        const double nextZ = m_translationZ +
            (nextSin - oldSin) * double(head.x) + (oldCos - nextCos) * double(head.z);
        const double pivotX = oldCos * double(head.x) + oldSin * double(head.z) + m_translationX;
        const double pivotZ = -oldSin * double(head.x) + oldCos * double(head.z) + m_translationZ;
        if (!floatRepresentable(nextX) || !floatRepresentable(nextZ) ||
            !floatRepresentable(pivotX) || !floatRepresentable(pivotZ) ||
            !std::isfinite(nextYaw) || !std::isfinite(nextCos) || !std::isfinite(nextSin)) return false;

        // Reconstruct a yaw-only rigid basis each time. Rounded float columns
        // never feed the next rotation, so scale/shear error cannot accumulate.
        glm::mat4 candidate(1.0f);
        candidate[0] = glm::vec4(float(nextCos), 0.0f, -float(nextSin), 0.0f);
        candidate[2] = glm::vec4(float(nextSin), 0.0f, float(nextCos), 0.0f);
        candidate[3] = glm::vec4(float(nextX), 0.0f, float(nextZ), 1.0f);
        m_yaw = nextYaw;
        m_translationX = nextX;
        m_translationZ = nextZ;
        worldFromTracking = candidate;
        return true;
    }

private:
    static bool floatRepresentable(double value) noexcept {
        return std::isfinite(value) &&
            std::abs(value) <= double(std::numeric_limits<float>::max());
    }

    double m_yaw = 0.0;
    double m_translationX = 0.0;
    double m_translationZ = 0.0;
};

inline TrackingFrame trackingInPlayerWorld(const TrackingFrame& raw, const glm::mat4& transform) {
    TrackingFrame result = raw;
    const glm::quat yaw = glm::quat_cast(glm::mat3(transform));
    auto apply = [&](TrackingPose& pose) {
        const glm::vec3 p = glm::vec3(transform * glm::vec4(posePosition(pose), 1.0f));
        const glm::quat q = yaw * poseRotation(pose);
        for (int i = 0; i < 3; ++i) pose.position[i] = p[i];
        pose.orientation[0] = q.x; pose.orientation[1] = q.y;
        pose.orientation[2] = q.z; pose.orientation[3] = q.w;
    };
    apply(result.headsetPose);
    apply(result.leftControllerPose);
    apply(result.rightControllerPose);
    return result;
}

} // namespace mdojo
