#pragma once

// Analytic entry of a linearly moving point into a fixed sphere/capsule.
// Subtract an actor's linear translation first for relative-motion queries.
#include <algorithm>
#include <cmath>
#include <limits>

#include "gameplay/SaberImpactMotion.h"

namespace mdojo {

struct ProjectileTravelHit {
    bool valid = false;
    bool hit = false;
    float fraction = 1.0f;
};

namespace projectile_detail {

// First entry of |p + t*d| <= radius, for t in [0,1]. Double coefficients
// avoid float cancellation at narrow/high-speed impacts. A tangent is contact.
inline double sphereEntry(const glm::dvec3& p, const glm::dvec3& d, double radius) {
    const double c = glm::dot(p, p) - radius * radius;
    if (c <= 0.0) return 0.0;
    const double a = glm::dot(d, d);
    const double b = glm::dot(p, d);  // quadratic is a*t^2 + 2*b*t + c
    const double discriminant = b*b - a*c;
    if (a == 0.0 || b >= 0.0 || discriminant < 0.0) return 2.0;
    // Equivalent to (-b-sqrt(D))/a, without subtraction of near equals.
    const double t = c / (-b + std::sqrt(discriminant));
    return t >= 0.0 && t <= 1.0 ? t : 2.0;
}

}  // namespace projectile_detail

[[nodiscard]] inline ProjectileTravelHit queryProjectileCapsuleTravel(
    const glm::vec3& start, const glm::vec3& end,
    const SaberSegment& capsule, float radius) noexcept {
    if (!finiteSaberVector(start) || !finiteSaberVector(end) ||
        !finiteSaberVector(capsule.base) || !finiteSaberVector(capsule.tip) ||
        !std::isfinite(radius) || radius < 0.0f) return {};
    const glm::dvec3 p = glm::dvec3(start) - glm::dvec3(capsule.base);
    const glm::dvec3 d = glm::dvec3(end) - glm::dvec3(start);
    const glm::dvec3 axis = glm::dvec3(capsule.tip) - glm::dvec3(capsule.base);
    const double length2 = glm::dot(axis, axis);
    double entry = projectile_detail::sphereEntry(p, d, radius);
    if (length2 > 0.0) {
        entry = std::min(entry, projectile_detail::sphereEntry(p - axis, d, radius));
        const double axisP = glm::dot(p, axis) / length2;
        const double axisD = glm::dot(d, axis) / length2;
        const glm::dvec3 perpendicularP = p - axis * axisP;
        const glm::dvec3 perpendicularD = d - axis * axisD;
        const double cylinder = projectile_detail::sphereEntry(perpendicularP, perpendicularD, radius);
        const double axial = axisP + cylinder * axisD;
        if (cylinder <= 1.0 && axial >= 0.0 && axial <= 1.0) entry = std::min(entry, cylinder);
    }
    return {true, entry <= 1.0, float(std::min(entry, 1.0))};
}

[[nodiscard]] inline ProjectileTravelHit queryProjectileSphereTravel(
    const glm::vec3& start, const glm::vec3& end,
    const glm::vec3& centerStart, const glm::vec3& centerEnd, float radius) noexcept {
    if (!finiteSaberVector(centerStart) || !finiteSaberVector(centerEnd)) return {};
    return queryProjectileCapsuleTravel(start - centerStart, end - centerEnd,
                                       SaberSegment{}, radius);
}

}  // namespace mdojo
