#pragma once

// Research-only returned-bolt armor against the same declared solids used
// for saber/head contact. Each accepted-step phase has its own continuous
// rigid motion; a stopped Dash has an explicitly frozen remainder. An
// unsupported segment or unknown history cannot certify a swept miss.

#include <algorithm>
#include <array>
#include <cmath>

#include "gameplay/combat/MeleeSolidTrajectory.h"

namespace mdojo {

[[nodiscard]] inline MeleeSolidContact queryMeleeSolidReturnArmor(
    const MeleeSolidTrajectory& trajectory, glm::dvec3 projectileStart,
    glm::dvec3 projectileEnd, double beginFraction, double endFraction,
    double projectileRadius) noexcept {
    MeleeSolidContact out;
    out.status = MeleeSolidContactStatus::InvalidInput;
    if (!std::isfinite(beginFraction) || !std::isfinite(endFraction) ||
        beginFraction < 0.0 || endFraction > 1.0 || endFraction <= beginFraction ||
        !std::isfinite(projectileRadius) || projectileRadius < 0.0 ||
        !melee_contact_detail::coordinateAdmitted(projectileStart) ||
        !melee_contact_detail::coordinateAdmitted(projectileEnd) ||
        !trajectory.complete()) return out;

    out.status = MeleeSolidContactStatus::NoContact;
    out.timeLower = out.timeUpper = endFraction;
    for (std::size_t i = 0; i < trajectory.count; ++i) {
        const MeleeSolidMotion& motion = trajectory.segments[i];
        const double first = std::max(beginFraction, motion.beginFraction);
        const double last = std::min(endFraction, motion.endFraction);
        if (last <= first) continue;
        if (!motion.continuous) {
            out.status = MeleeSolidContactStatus::Unavailable;
            out.timeLower = first;
            out.timeUpper = last;
            return out;
        }
        const double alpha = (first - beginFraction) / (endFraction - beginFraction);
        const double beta = (last - beginFraction) / (endFraction - beginFraction);
        const glm::dvec3 a = glm::mix(projectileStart, projectileEnd, alpha);
        const glm::dvec3 b = glm::mix(projectileStart, projectileEnd, beta);
        const double scale = motion.endFraction - motion.beginFraction;
        MeleeSolidMotion part{};
        part.beginFraction = first;
        part.endFraction = last;
        part.continuous = true;
        const double subsegmentRatio = (last - first) / scale;
        part.rotorAccelerationTerm = motion.rotorAccelerationTerm *
                                     subsegmentRatio * subsegmentRatio;
        part.previous = melee_contact_detail::bodyAt(motion, (first - motion.beginFraction) / scale);
        part.current = melee_contact_detail::bodyAt(motion, (last - motion.beginFraction) / scale);
        if (!melee_contact_detail::admitBody(part)) return {};

        // Conservative bounding-sphere rejection. Relative endpoint centers
        // interpolate linearly on each (nonaccelerating) kinematic segment;
        // rotation changes the solid's orientation, not its bounding sphere.
        const glm::dvec3 relativeA = a - part.previous.position;
        const glm::dvec3 relativeB = b - part.current.position;
        const glm::dvec3 difference = relativeB - relativeA;
        const double length2 = glm::dot(difference, difference);
        const double fraction = length2 > 0.0
            ? std::clamp(-glm::dot(relativeA, difference) / length2, 0.0, 1.0) : 0.0;
        const glm::dvec3 closest = relativeA + fraction * difference;
        const double radius = MeleeSolidGeometry::kBoundingRadiusM + projectileRadius +
                              MeleeSolidContactBudget::kSeparationErrorM;
        if (glm::dot(closest, closest) > radius * radius) continue;
        auto pointAt = [&](double local) noexcept {
            const glm::dvec3 point = glm::mix(a, b, local);
            return std::array<glm::dvec3, 2>{point, point};
        };
        const auto result = melee_contact_detail::sweep(
            part, pointAt, glm::length(b - a), projectileRadius, projectileRadius,
            false, true, MeleeSolidGeometry::kAllParts,
            MeleeSolidContactBudget::kMaxEvaluations);
        if (result.status != MeleeSolidContactStatus::NoContact) return result;
    }
    return out;
}

// Retain the B2c1 single-motion source API for existing research callers.
// The unspent interval is explicitly frozen, never extrapolated as a Dash.
[[nodiscard]] inline MeleeSolidContact queryMeleeSolidReturnArmor(
    MeleeSolidMotion motion, glm::dvec3 projectileStart,
    glm::dvec3 projectileEnd, double beginFraction, double endFraction,
    double projectileRadius) noexcept {
    MeleeSolidTrajectory trajectory;
    if (motion.beginFraction != 0.0 ||
        !trajectory.append(motion)) return {};
    if (motion.endFraction < 1.0) {
        MeleeSolidMotion frozen{};
        frozen.previous = frozen.current = motion.current;
        frozen.beginFraction = motion.endFraction;
        frozen.endFraction = 1.0;
        frozen.continuous = motion.continuous;
        if (!trajectory.append(frozen)) return {};
    }
    return queryMeleeSolidReturnArmor(trajectory, projectileStart, projectileEnd,
                                     beginFraction, endFraction, projectileRadius);
}

} // namespace mdojo
