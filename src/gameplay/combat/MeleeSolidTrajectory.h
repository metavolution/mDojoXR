#pragma once

// One actor's bounded piecewise exact-solid trajectory over one accepted
// rules step. Segments are non-overlapping and continuous in position, rotor
// phase and orientation. The last segment must end at step fraction 1.
// No heap allocation, native handles, or independent gameplay authority.

#include <array>
#include <cmath>
#include <cstdint>

#include "gameplay/combat/MeleeSolidContact.h"

namespace mdojo {

struct MeleeSolidTrajectory {
    static constexpr std::size_t kMaxSegments = 5;
    std::array<MeleeSolidMotion, kMaxSegments> segments{};
    std::uint8_t count = 0;
    bool rejected = false;

    [[nodiscard]] bool append(const MeleeSolidMotion& motion) noexcept {
        constexpr double eps = 1.0e-7;
        if (rejected || count >= kMaxSegments ||
            !std::isfinite(motion.beginFraction) || !std::isfinite(motion.endFraction) ||
            !std::isfinite(motion.previous.rotorAngle) || !std::isfinite(motion.current.rotorAngle) ||
            !std::isfinite(motion.rotorAccelerationTerm) ||
            !melee_contact_detail::coordinateAdmitted(motion.previous.position) ||
            !melee_contact_detail::coordinateAdmitted(motion.current.position) ||
            motion.beginFraction < 0.0 || motion.endFraction > 1.0 ||
            motion.endFraction <= motion.beginFraction ||
            (count == 0 && motion.beginFraction != 0.0)) {
            rejected = true;
            return false;
        }
        MeleeSolidPose first = motion.previous, last = motion.current;
        if (!normalizeMeleeSolidPose(first) || !normalizeMeleeSolidPose(last)) {
            rejected = true;
            return false;
        }
        if (count != 0) {
            const auto& prev = segments[count - 1];
            MeleeSolidPose previousEnd = prev.current;
            if (!normalizeMeleeSolidPose(previousEnd)) { rejected = true; return false; }
            if (std::abs(prev.endFraction - motion.beginFraction) > eps ||
                glm::length(prev.current.position - motion.previous.position) > eps ||
                std::abs(prev.current.rotorAngle - motion.previous.rotorAngle) > eps ||
                std::abs(glm::dot(previousEnd.orientation, first.orientation)) < 1.0 - eps) {
                rejected = true;
                return false;
            }
        }
        segments[count++] = motion;
        return true;
    }

    [[nodiscard]] bool complete() const noexcept {
        return !rejected && count != 0 &&
               std::abs(segments[count - 1].endFraction - 1.0) <= 1.0e-7;
    }
};

} // namespace mdojo
