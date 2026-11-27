#pragma once

// Scale-invariant triangle quality predicates shared by every CPU geometry
// stage that has to decide "is this triangle meaningful?".
//
// Why a shared header: the asset-style surface catalog (UV evidence) and the
// MikkTSpace tangent preparation must agree on which triangles are degenerate.
// If one stage uses an absolute epsilon and the other a relative one, a
// triangle can be "fine" for one and "broken" for the other, and a whole style
// is rejected over invisible slivers. One definition, one set of constants.
//
// The math — shape ratio:
//
//        rho = |e1 x e2| / Lmax^2
//
//   |e1 x e2| is twice the triangle area, Lmax the longest edge. rho is
//   dimensionless: ~0.866 for an equilateral triangle, -> 0 for a collinear
//   sliver, and unchanged by uniform scaling (area ~ s^2, Lmax^2 ~ s^2).
//   An asset authored in millimetres or kilometres is therefore judged by its
//   *shape*, never by its *size*.
//
// Threshold consistency (box-projected / repeat-scaled UV charts):
//   * orthographic projection onto the dominant plane keeps
//     area >= area/sqrt(3) and never lengthens edges   -> rho / sqrt(3);
//   * anisotropic repeat scaling with aspect k (<= 5 in shipped styles)
//     changes rho by at most a factor 1/k.
//   So rho_uv >= rho_3d / 8.7. The 100x gap between kSliverShapeRatio and
//   kUvCollapseShapeRatio guarantees every admitted geometric triangle stays
//   UV-usable after generated charts.

#include <algorithm>
#include <cmath>

#include <glm/geometric.hpp>

#include "mgfx/math/Types.h"

namespace mgfx::math {

// Below this 3D shape ratio a triangle covers essentially no pixels.
inline constexpr float kSliverShapeRatio = 1.0e-4f;
// Below this UV shape ratio the UV->position Jacobian is numerically singular,
// i.e. no tangent direction can be derived from the chart.
inline constexpr float kUvCollapseShapeRatio = 1.0e-6f;

// Twice the signed area of a 2D triangle (the 2D cross product).
[[nodiscard]] inline float doubleArea(const vec2& a, const vec2& b, const vec2& c) noexcept {
    const vec2 d1 = b - a;
    const vec2 d2 = c - a;
    return d1.x * d2.y - d1.y * d2.x;
}

// Twice the (unsigned) area of a 3D triangle.
[[nodiscard]] inline float doubleArea(const vec3& a, const vec3& b, const vec3& c) noexcept {
    return glm::length(glm::cross(b - a, c - a));
}

template <typename V>
[[nodiscard]] inline float longestEdgeSquared(const V& a, const V& b, const V& c) noexcept {
    return std::max({glm::dot(b - a, b - a), glm::dot(c - b, c - b), glm::dot(a - c, a - c)});
}

// rho = |2*area| / Lmax^2 in [0, ~0.866]. Returns 0 for a point-collapsed or
// non-finite triangle so callers can treat "unknown" as "degenerate"
// (fail-closed for evidence, never a division by zero).
template <typename V>
[[nodiscard]] inline float shapeRatio(const V& a, const V& b, const V& c) noexcept {
    const float edge2 = longestEdgeSquared(a, b, c);
    const float area2 = std::abs(doubleArea(a, b, c));
    if (!std::isfinite(edge2) || !std::isfinite(area2) || edge2 <= 0.0f) return 0.0f;
    return area2 / edge2;
}

[[nodiscard]] inline bool isSliver(const vec3& a, const vec3& b, const vec3& c) noexcept {
    return shapeRatio(a, b, c) <= kSliverShapeRatio;
}

[[nodiscard]] inline bool isUvCollapsed(const vec2& a, const vec2& b, const vec2& c) noexcept {
    return shapeRatio(a, b, c) <= kUvCollapseShapeRatio;
}

// Deterministic unit tangent perpendicular to a unit normal n.
// Branchless orthonormal basis of Duff et al., "Building an Orthonormal Basis,
// Revisited" (JCGT 2017): for s = sign(n.z), a = -1/(s + n.z), b = n.x*n.y*a,
// t = (1 + s*n.x^2*a, s*b, -s*n.x) is exactly orthogonal to n with |t| = 1.
// Used only where no UV chart exists to define a direction.
[[nodiscard]] inline vec3 anyPerpendicular(const vec3& unitNormal) noexcept {
    const float s = std::copysign(1.0f, unitNormal.z);
    const float a = -1.0f / (s + unitNormal.z);
    const float b = unitNormal.x * unitNormal.y * a;
    return vec3(1.0f + s * unitNormal.x * unitNormal.x * a, s * b, -s * unitNormal.x);
}

}  // namespace mgfx::math
