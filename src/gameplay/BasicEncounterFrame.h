#pragma once

// BasicEncounterFrame — one explicit spatial contract for Basic free-play.
//
// The authored Basic layout was originally written directly in tracking/world
// coordinates around a synthetic standing user at (0, 1.70, 0) facing -Z.
// That happens to match the desktop mock, but it is not an OpenXR guarantee:
// XR_REFERENCE_SPACE_TYPE_LOCAL is stationary, yet its origin is not a product
// contract for the player's floor, height, or initial yaw.
//
// This small value type converts those authored coordinates into the current
// tracking-continuity segment. It captures the first trustworthy headset pose,
// keeps +Y gravity-aligned, and uses only the headset's horizontal forward
// direction. The resulting target/drone positions are ordinary canonical world
// coordinates again; CombatArena and rendering do not need to know that an
// encounter frame exists.
//
// Educational geometry:
//   authoredDelta = authoredPoint - authoredHead
//   worldPoint     = trackedHead
//                  + right   * authoredDelta.x
//                  + up      * authoredDelta.y
//                  + back    * authoredDelta.z
//
// With an identity headset pose, right=(+X), up=(+Y), back=(+Z), so the
// historical desktop/mock coordinates are reproduced exactly. On Quest, the
// same layout is translated and yaw-rotated around the player instead of being
// accidentally attached to the OpenXR LOCAL origin.

#include <array>
#include <cmath>
#include <cstddef>

#include <glm/glm.hpp>

#include "tracking/TrackingFrame.h"
#include "tracking/TrackingPoseMath.h"

namespace mdojo {

struct BasicMarksmanSpawn {
    glm::vec3 authoredPosition{0.0f};
    float phase = 0.0f;
};

struct BasicEncounterLayout {
    // One independent target per lateral lane. Ring slots alternate right,
    // left, so each target advances by this count to stay in its own lane.
    static constexpr std::size_t kPracticeTargetCount = 2;
    // The historical/mock authoring reference. Keeping it explicit makes the
    // conversion reversible and preserves the existing deterministic desktop
    // baseline when the synthetic head is at its normal 1.70 m pose.
    static constexpr glm::vec3 kAuthoredHead{0.0f, 1.70f, 0.0f};

    static constexpr std::array<glm::vec3, 4> kTargetSpots{
        glm::vec3( 0.95f, 1.35f, -0.35f),
        glm::vec3(-0.95f, 1.35f, -0.35f),
        glm::vec3( 1.00f, 1.50f, -0.25f),
        glm::vec3(-1.00f, 1.50f, -0.25f),
    };
    static_assert(kTargetSpots.size() % kPracticeTargetCount == 0);

    static constexpr std::array<BasicMarksmanSpawn, 2> kMarksmen{
        BasicMarksmanSpawn{glm::vec3( 1.7f, 1.7f, -3.4f), 0.0f},
        BasicMarksmanSpawn{glm::vec3(-1.6f, 1.9f, -3.0f), 2.1f},
    };

    // Applied after recipe actor classification so only laser marksmen rise;
    // melee buzzsaws and reachable practice targets retain their authored height.
    static constexpr float kMarksmanHeightOffsetM = 1.0f;

    // Fair target envelope in the authored frame. Adaptive reach warping may
    // move a target inside this box, never outside it. Transforming the box via
    // BasicEncounterFrame keeps the same player-relative limits on Quest.
    static constexpr glm::vec3 kTargetMin{-1.05f, 1.10f, -0.50f};
    static constexpr glm::vec3 kTargetMax{ 1.05f, 1.85f, -0.25f};
    // Keep the central forward combat sight line clear, including respawns
    // biased toward a cold reach cell on the opposite side of the body.
    static constexpr float kTargetLaneInnerX = 0.85f;
};

class BasicEncounterFrame {
public:
    [[nodiscard]] bool valid() const noexcept { return m_valid; }

    void reset() noexcept {
        m_valid = false;
        m_origin = glm::vec3(0.0f);
        m_right = glm::vec3(1.0f, 0.0f, 0.0f);
        m_back = glm::vec3(0.0f, 0.0f, 1.0f);
    }

    // Capture one continuity-segment anchor. Once valid, ordinary head motion
    // does not drag the dojo around the player; only an explicit source/
    // kinematic continuity break invalidates this frame.
    [[nodiscard]] bool acquire(const TrackingFrame& tracking) noexcept {
        if (m_valid) return true;
        if (tracking.headsetTracked == 0) return false;
        const glm::vec3 origin = posePosition(tracking.headsetPose);
        if (!std::isfinite(origin.x) || !std::isfinite(origin.y) ||
            !std::isfinite(origin.z)) return false;

        glm::vec3 forward = poseRotation(tracking.headsetPose) *
                            glm::vec3(0.0f, 0.0f, -1.0f);
        forward.y = 0.0f;
        const float forwardLength2 = glm::dot(forward, forward);
        // A nearly vertical/degenerate forward vector cannot define a stable
        // horizontal yaw. Fail closed for this sample and try again later.
        if (!(forwardLength2 > 1.0e-6f) || !std::isfinite(forwardLength2)) {
            return false;
        }
        forward *= 1.0f / std::sqrt(forwardLength2);

        const glm::vec3 up(0.0f, 1.0f, 0.0f);
        glm::vec3 right = glm::cross(forward, up);
        const float rightLength2 = glm::dot(right, right);
        if (!(rightLength2 > 1.0e-6f) || !std::isfinite(rightLength2)) {
            return false;
        }
        right *= 1.0f / std::sqrt(rightLength2);

        m_origin = origin;
        m_right = right;
        m_back = -forward;
        m_valid = true;
        return true;
    }

    [[nodiscard]] glm::vec3 toWorld(const glm::vec3& authoredPoint) const noexcept {
        if (!m_valid) return authoredPoint;
        const glm::vec3 d = authoredPoint - BasicEncounterLayout::kAuthoredHead;
        return m_origin + m_right * d.x + glm::vec3(0.0f, d.y, 0.0f) + m_back * d.z;
    }

    // Presentation consumes the same frozen frame as targets/drones. Columns
    // are the yaw basis; translation maps the authored head onto the startup
    // head. Never transform live tracking or follow subsequent head movement.
    [[nodiscard]] glm::mat4 worldFromAuthored() const noexcept {
        if (!m_valid) return glm::mat4(1.0f);
        return glm::mat4(glm::vec4(m_right, 0.0f),
                         glm::vec4(0.0f, 1.0f, 0.0f, 0.0f),
                         glm::vec4(m_back, 0.0f),
                         glm::vec4(toWorld(glm::vec3(0.0f)), 1.0f));
    }

    [[nodiscard]] glm::vec3 toAuthored(const glm::vec3& worldPoint) const noexcept {
        if (!m_valid) return worldPoint;
        const glm::vec3 d = worldPoint - m_origin;
        return BasicEncounterLayout::kAuthoredHead + glm::vec3(
            glm::dot(d, m_right), d.y, glm::dot(d, m_back));
    }

    [[nodiscard]] glm::vec3 clampTargetWorld(const glm::vec3& worldPoint) const noexcept {
        if (!m_valid) return worldPoint;
        const glm::vec3 authored = glm::clamp(
            toAuthored(worldPoint), BasicEncounterLayout::kTargetMin,
            BasicEncounterLayout::kTargetMax);
        return toWorld(authored);
    }

private:
    bool m_valid = false;
    // m_origin is the tracked head position corresponding to kAuthoredHead.
    glm::vec3 m_origin{0.0f};
    glm::vec3 m_right{1.0f, 0.0f, 0.0f};
    // +Z in the authored frame points backward; headset forward is therefore
    // -m_back. Naming the stored basis this way keeps toWorld() algebra direct.
    glm::vec3 m_back{0.0f, 0.0f, 1.0f};
};

}  // namespace mdojo
