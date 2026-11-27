#pragma once

// Pure closest witnesses for a segment and the union of declared closed solids.
// Double arithmetic limits cancellation at triangle edges. There is no hitbox
// inflation here: capsule radius is applied only by the contact query.
#include <algorithm>
#include <limits>
#include "gameplay/combat/MeleeSolidGeometry.h"

namespace mdojo {

struct MeleeSolidDistance {
    bool valid = false;
    double distance = 0.0;
    double segmentFraction = 0.0;
    std::uint8_t part = 0;
    glm::dvec3 segmentPoint{0.0}, solidPoint{0.0}; // world witnesses
    glm::dvec3 partLocalPoint{0.0}, bodyLocalPoint{0.0};
    glm::dvec3 normal{0.0}; // solid -> segment; invalid for interior/zero separation
    bool normalValid = false;
};

namespace melee_distance_detail {

struct Witness {
    double distance2 = std::numeric_limits<double>::infinity();
    double fraction = 0.0;
    glm::dvec3 segment{0.0}, solid{0.0};
};

inline void offer(Witness& best, const glm::dvec3& p, const glm::dvec3& q,
                  double fraction) noexcept {
    const double d2 = glm::dot(p - q, p - q);
    if (d2 < best.distance2) best = {d2, fraction, p, q};
}

// Orthogonal projection belongs to one of a triangle's seven Voronoi regions:
// three vertices, three edges, or its interior. All triangles here are fixed,
// nondegenerate geometry; a point segment is valid for a head-sphere query.
[[nodiscard]] inline glm::dvec3 trianglePoint(const glm::dvec3& p,
    const glm::dvec3& a, const glm::dvec3& b, const glm::dvec3& c) noexcept {
    const auto ab = b - a, ac = c - a, ap = p - a;
    const double d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) return a;
    const auto bp = p - b;
    const double d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) return b;
    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) return a + ab * (d1 / (d1 - d3));
    const auto cp = p - c;
    const double d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) return c;
    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) return a + ac * (d2 / (d2 - d6));
    const double va = d3 * d6 - d5 * d4;
    if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0)
        return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const double inverse = 1.0 / (va + vb + vc);
    return a + ab * (vb * inverse) + ac * (vc * inverse);
}

inline void segmentPair(Witness& best, const glm::dvec3& p,
    const glm::dvec3& end, const glm::dvec3& q, const glm::dvec3& qEnd) noexcept {
    const auto u = end - p, v = qEnd - q, r = p - q;
    const double a = glm::dot(u, u), b = glm::dot(u, v), c = glm::dot(v, v);
    const double d = glm::dot(u, r), e = glm::dot(v, r);
    double s = 0, t = 0;
    if (a == 0 && c == 0) { offer(best, p, q, 0); return; }
    if (a == 0) t = std::clamp(e / c, 0.0, 1.0);
    else if (c == 0) s = std::clamp(-d / a, 0.0, 1.0);
    else {
        const double denominator = a * c - b * b;
        // Parallel lines use endpoint clamping. Do not replace merely shallow
        // angles by parallel geometry: that can overestimate separation.
        if (denominator > 0)
            s = std::clamp((b * e - c * d) / denominator, 0.0, 1.0);
        t = (b * s + e) / c;
        if (t < 0) { t = 0; s = std::clamp(-d / a, 0.0, 1.0); }
        else if (t > 1) { t = 1; s = std::clamp((b - d) / a, 0.0, 1.0); }
    }
    offer(best, p + s * u, q + t * v, s);
}

template<std::size_t V, std::size_t F>
[[nodiscard]] inline Witness solidDistance(const glm::dvec3& p,
    const glm::dvec3& end, const MeleeConvexSolid<V, F>& solid) noexcept {
    Witness best;
    // Intersect the segment's parameter interval with every inward half-space.
    // This also recognizes segments wholly inside, whose boundary distance is
    // positive although their distance to the closed *volume* is zero.
    double enter = 0, leave = 1;
    bool intersects = true;
    for (const auto& face : solid.faces) {
        const auto a = solid.vertices[face[0]], b = solid.vertices[face[1]],
                   c = solid.vertices[face[2]];
        const auto normal = glm::cross(b - a, c - a);
        const double start = glm::dot(normal, p - a);
        const double change = glm::dot(normal, end - p);
        if (change == 0) { if (start > 0) intersects = false; }
        else if (change < 0) enter = std::max(enter, -start / change);
        else leave = std::min(leave, -start / change);
    }
    if (intersects && enter <= leave) {
        const auto point = p + enter * (end - p);
        return {0, enter, point, point};
    }
    for (const auto& face : solid.faces) {
        const auto a = solid.vertices[face[0]], b = solid.vertices[face[1]],
                   c = solid.vertices[face[2]];
        offer(best, p, trianglePoint(p, a, b, c), 0);
        offer(best, end, trianglePoint(end, a, b, c), 1);
        segmentPair(best, p, end, a, b);
        segmentPair(best, p, end, b, c);
        segmentPair(best, p, end, c, a);
    }
    return best;
}

} // namespace melee_distance_detail

[[nodiscard]] inline MeleeSolidDistance queryMeleeSolidDistance(
    const glm::dvec3& segmentStart, const glm::dvec3& segmentEnd,
    MeleeSolidPose pose, std::uint8_t parts = MeleeSolidGeometry::kAllParts) noexcept {
    MeleeSolidDistance result;
    if (!finiteMeleeVector(segmentStart) || !finiteMeleeVector(segmentEnd) ||
        !normalizeMeleeSolidPose(pose) || parts == 0 ||
        (parts & ~MeleeSolidGeometry::kAllParts) != 0) return result;
    double best = std::numeric_limits<double>::infinity();
    for (std::uint8_t part = 0; part < MeleeSolidGeometry::kPartCount; ++part) {
        if ((parts & (1u << part)) == 0) continue;
        const auto rotation = meleeSolidPartRotation(pose, part);
        const auto inverse = glm::conjugate(rotation);
        const auto p = inverse * (segmentStart - pose.position);
        const auto end = inverse * (segmentEnd - pose.position);
        const auto witness = part == 0
            ? melee_distance_detail::solidDistance(p, end, kMeleeShellSolid)
            : melee_distance_detail::solidDistance(p, end, kMeleeKnifeSolid);
        if (!std::isfinite(witness.distance2)) return {};
        if (witness.distance2 >= best) continue; // ties retain stable part order
        best = witness.distance2;
        result.part = part;
        result.segmentFraction = witness.fraction;
        result.partLocalPoint = witness.solid;
        result.solidPoint = pose.position + rotation * witness.solid;
        result.segmentPoint = pose.position + rotation * witness.segment;
        result.bodyLocalPoint = glm::conjugate(pose.orientation) *
                                (result.solidPoint - pose.position);
        if (best == 0) break; // zero is the minimum; stable first-part ownership
    }
    result.distance = std::sqrt(best);
    result.normalValid = result.distance > 1.0e-12;
    if (result.normalValid)
        result.normal = (result.segmentPoint - result.solidPoint) / result.distance;
    result.valid = std::isfinite(result.distance) && finiteMeleeVector(result.solidPoint) &&
                   finiteMeleeVector(result.segmentPoint) && finiteMeleeVector(result.normal);
    return result;
}

} // namespace mdojo
