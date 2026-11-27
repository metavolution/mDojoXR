#pragma once

// Derived impact motion over canonical evidence. Never modifies recorded poses
// or borrows presentation history. Velocity uses pose time, energy uses rules
// time; a missing predecessor is an anchor, not a zero-speed measurement.

#include <cmath>
#include <cstdint>

#include "gameplay/Saber.h"

namespace mdojo {

struct SaberGripPose {
    glm::vec3 position{0.0f};
    glm::quat orientation{1.0f, 0.0f, 0.0f, 0.0f};
};

inline bool finiteSaberVector(const glm::vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// Normalize only a private derived copy. Double arithmetic avoids overflow
// when a finite but malformed source quaternion has very large components.
inline bool normalizeSaberGripPose(SaberGripPose& pose) noexcept {
    if (!finiteSaberVector(pose.position)) return false;
    const auto q = pose.orientation;
    const double norm2 = double(q.w)*q.w + double(q.x)*q.x +
                         double(q.y)*q.y + double(q.z)*q.z;
    if (!std::isfinite(norm2) || norm2 < 1.0e-12) return false;
    const double inverseNorm = 1.0 / std::sqrt(norm2);
    pose.orientation = glm::quat(float(q.w * inverseNorm), float(q.x * inverseNorm),
                                float(q.y * inverseNorm), float(q.z * inverseNorm));
    return true;
}

inline glm::vec3 saberRotationVector(glm::quat from, glm::quat to) noexcept {
    // q and -q encode the same orientation. Use the shortest world-space arc.
    if (glm::dot(from, to) < 0.0f) to = -to;
    const glm::quat delta = to * glm::conjugate(from);
    const glm::vec3 imaginary(delta.x, delta.y, delta.z);
    const float sine = glm::length(imaginary);
    if (sine < 1.0e-7f) return imaginary * 2.0f;
    return imaginary * (2.0f * std::atan2(sine, glm::max(0.0f, delta.w)) / sine);
}

enum class SaberMotionStatus : uint8_t {
    Untracked, InvalidPose, Anchored, SourceChanged, InvalidInterval,
    ImplausibleMotion, Available,
};

enum class SaberMotionTimeBasis : uint8_t { Unavailable, PoseTimestamp, Observation };

struct SaberImpactMotion {
    SaberGripPose previous;
    SaberGripPose current;
    glm::vec3 gripVelocity{0.0f};       // world m/s
    glm::vec3 angularVelocity{0.0f};    // world rad/s
    float poseDeltaSeconds = 0.0f;
    SaberMotionStatus status = SaberMotionStatus::Untracked;
    SaberMotionTimeBasis timeBasis = SaberMotionTimeBasis::Unavailable;
    bool geometryValid = false;

    [[nodiscard]] bool available() const noexcept {
        return status == SaberMotionStatus::Available;
    }

    [[nodiscard]] glm::vec3 surfaceVelocity(const glm::vec3& surfacePoint,
                                          const glm::vec3& gripAtContact) const noexcept {
        return available()
            ? gripVelocity + glm::cross(angularVelocity, surfacePoint - gripAtContact)
            : glm::vec3(0.0f);
    }
};

class SaberImpactMotionTracker {
public:
    // Evidence admission limits, not speed clamps or human-performance grades.
    static constexpr float kMinIntervalSeconds = 0.0001f;
    static constexpr float kMaxIntervalSeconds = 0.1f;
    static constexpr float kMaxGripSpeed = 20.0f;
    static constexpr float kMaxAngularSpeed = 80.0f;

    void reset() noexcept { m_anchored = false; m_motion = {}; }
    [[nodiscard]] const SaberImpactMotion& motion() const noexcept { return m_motion; }

    void observe(float observationDt, const TrackingFrame& frame) noexcept {
        m_motion = {};
        if (!frame.rightControllerTracked) { m_anchored = false; return; }
        SaberGripPose pose{posePosition(frame.rightControllerPose),
                          poseRotation(frame.rightControllerPose)};
        if (!normalizeSaberGripPose(pose)) {
            m_motion.status = SaberMotionStatus::InvalidPose;
            m_anchored = false;
            return;
        }
        m_motion.geometryValid = true;
        m_motion.previous = m_motion.current = pose;
        m_motion.status = SaberMotionStatus::Anchored;
        if (m_anchored) {
            m_motion.status = SaberMotionStatus::InvalidInterval;
            if (frame.sourceKind != m_sourceKind) {
                m_motion.status = SaberMotionStatus::SourceChanged;
            } else if (std::isfinite(observationDt) &&
                       observationDt >= kMinIntervalSeconds &&
                       observationDt <= kMaxIntervalSeconds) {
                float poseDt = 0.0f;
                SaberMotionTimeBasis basis = SaberMotionTimeBasis::Unavailable;
                if (m_timestamp == 0 && frame.sourceTimestampNs == 0) {
                    // A source with no pose clock has an explicit admitted-time
                    // fallback. A broken previously present clock does not.
                    poseDt = observationDt;
                    basis = SaberMotionTimeBasis::Observation;
                } else if (m_timestamp != 0 && frame.sourceTimestampNs != 0 &&
                           frame.sourceTimestampNs > m_timestamp) {
                    // Unsigned subtraction is exact even across the signed zero
                    // boundary; reject large gaps before converting to float.
                    const uint64_t ns = uint64_t(frame.sourceTimestampNs) - uint64_t(m_timestamp);
                    if (ns >= 100000 && ns <= 100000000) {
                        poseDt = float(double(ns) * 1.0e-9);
                        basis = SaberMotionTimeBasis::PoseTimestamp;
                    }
                }
                if (basis != SaberMotionTimeBasis::Unavailable) {
                    const glm::vec3 velocity = (pose.position - m_previous.position) / poseDt;
                    const glm::vec3 omega = saberRotationVector(
                        m_previous.orientation, pose.orientation) / poseDt;
                    m_motion.status = SaberMotionStatus::ImplausibleMotion;
                    if (finiteSaberVector(velocity) && finiteSaberVector(omega) &&
                        glm::length(velocity) <= kMaxGripSpeed &&
                        glm::length(omega) <= kMaxAngularSpeed) {
                        m_motion.previous = m_previous;
                        m_motion.gripVelocity = velocity;
                        m_motion.angularVelocity = omega;
                        m_motion.poseDeltaSeconds = poseDt;
                        m_motion.timeBasis = basis;
                        m_motion.status = SaberMotionStatus::Available;
                    }
                }
            }
        }
        // Every rejected interval re-anchors at this usable sample. Never keep
        // the last successful swing velocity through a dropout or bad clock.
        m_previous = pose;
        m_timestamp = frame.sourceTimestampNs;
        m_sourceKind = frame.sourceKind;
        m_anchored = true;
    }

private:
    SaberGripPose m_previous;
    SaberImpactMotion m_motion;
    int64_t m_timestamp = 0;
    uint8_t m_sourceKind = 0;
    bool m_anchored = false;
};

}  // namespace mdojo
