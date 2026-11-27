#pragma once

// Exact & Smooth Signed Distance Field (SDF) Primitives and Symmetry Operators
// for `mgfx::procedural2B`:
//   - Polynomial Smooth-Min / Smooth-Max / Chamfer / Onion Shell
//   - 2D/3D Segment & Capsule SDF with closest arc-length parameter t in [0, 1]
//   - 2D/3D Box & Rounded-Box SDF
//   - Dihedral D_n Kaleidoscope Fold & Z_2 x Z_2 Reflection Symmetries
//   - Axial Hexagonal Honeycomb Lattice & Traditional Japanese Kumiko
//     (*Asanoha* hemp-leaf star & *Kikko* tortoise-shell) Fretwork SDFs.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

#include "mgfx/math/Types.h"

namespace mgfx::procedural2B::math2B {

struct SmoothBlendResult {
    float distance = 0.0f;
    float blendFactor = 0.0f; // 0 -> purely a, 1 -> purely b
};

// C1 polynomial smooth minimum (Inigo Quilez formulation) with blend weight.
[[nodiscard]] inline SmoothBlendResult sminPoly(float a, float b, float k) noexcept {
    if (k <= 1.0e-6f) {
        return {std::min(a, b), (b < a) ? 1.0f : 0.0f};
    }
    const float h = std::clamp(0.5f + 0.5f * (b - a) / k, 0.0f, 1.0f);
    const float d = b * (1.0f - h) + a * h - k * h * (1.0f - h);
    return {d, 1.0f - h};
}

[[nodiscard]] inline float smaxPoly(float a, float b, float k) noexcept {
    return -sminPoly(-a, -b, k).distance;
}

[[nodiscard]] inline float sdfOnion(float d, float halfThickness) noexcept {
    return std::abs(d) - halfThickness;
}

[[nodiscard]] inline float sdfChamferUnion(float a, float b, float r) noexcept {
    return std::min(std::min(a, b), (a - r + b) * 0.70710678f);
}

struct SegmentProjection {
    float distance = 0.0f;
    float t = 0.0f; // clamped normalized parameter along [a, b] in [0, 1]
};

[[nodiscard]] inline SegmentProjection sdfSegment2D(const math::vec2& p,
                                                    const math::vec2& a,
                                                    const math::vec2& b) noexcept {
    const math::vec2 pa = p - a;
    const math::vec2 ba = b - a;
    const float denom = glm::dot(ba, ba);
    const float t = (denom > 1.0e-12f)
        ? std::clamp(glm::dot(pa, ba) / denom, 0.0f, 1.0f)
        : 0.0f;
    return {glm::length(pa - ba * t), t};
}

[[nodiscard]] inline SegmentProjection sdfSegment3D(const math::vec3& p,
                                                    const math::vec3& a,
                                                    const math::vec3& b) noexcept {
    const math::vec3 pa = p - a;
    const math::vec3 ba = b - a;
    const float denom = glm::dot(ba, ba);
    const float t = (denom > 1.0e-12f)
        ? std::clamp(glm::dot(pa, ba) / denom, 0.0f, 1.0f)
        : 0.0f;
    return {glm::length(pa - ba * t), t};
}

// Variable-radius tapered capsule SDF in 2D.
[[nodiscard]] inline float sdfTaperedCapsule2D(const math::vec2& p,
                                               const math::vec2& a,
                                               const math::vec2& b,
                                               float ra,
                                               float rb) noexcept {
    const auto proj = sdfSegment2D(p, a, b);
    const float r = ra + (rb - ra) * proj.t;
    return proj.distance - r;
}

[[nodiscard]] inline float sdfRoundedBox2D(const math::vec2& p,
                                           const math::vec2& halfExtents,
                                           float radius) noexcept {
    const math::vec2 q = glm::abs(p) - (halfExtents - math::vec2(radius));
    return glm::length(glm::max(q, math::vec2(0.0f))) +
           std::min(std::max(q.x, q.y), 0.0f) - radius;
}

[[nodiscard]] inline float sdfRoundedBox3D(const math::vec3& p,
                                           const math::vec3& halfExtents,
                                           float radius) noexcept {
    const math::vec3 q = glm::abs(p) - (halfExtents - math::vec3(radius));
    return glm::length(glm::max(q, math::vec3(0.0f))) +
           std::min(std::max(q.x, std::max(q.y, q.z)), 0.0f) - radius;
}

// Z_2 x Z_2 bilateral quadrant reflection fold.
[[nodiscard]] inline math::vec2 foldBilateral2D(const math::vec2& p) noexcept {
    return glm::abs(p);
}

// Dihedral D_n kaleidoscope symmetry fold into fundamental wedge angle [0, pi/n].
[[nodiscard]] inline math::vec2 foldDihedral2D(const math::vec2& p,
                                               std::uint32_t nFold) noexcept {
    if (nFold <= 1u) return p;
    const float r = glm::length(p);
    if (r <= 1.0e-9f) return math::vec2(0.0f);
    const float sector = 2.0f * std::numbers::pi_v<float> / static_cast<float>(nFold);
    float angle = std::atan2(p.y, p.x);
    if (angle < 0.0f) angle += 2.0f * std::numbers::pi_v<float>;
    angle = std::fmod(angle, sector);
    if (angle > 0.5f * sector) {
        angle = sector - angle;
    }
    return {r * std::cos(angle), r * std::sin(angle)};
}

struct HexCellSample {
    math::ivec2 axial{0, 0};      // axial (q, r) hex coordinates
    math::vec2 cellCenter{0.0f};  // world/UV center of enclosing hex
    math::vec2 localPos{0.0f};    // p - cellCenter
    float edgeDistance = 0.0f;    // >= 0 inside cell, 0 on hex wall boundary
    float radialApothem = 1.0f;
};

// Exact flat-topped hexagonal honeycomb lattice decomposition.
// `hexRadius` is the circumradius R (apothem = R * sqrt(3)/2).
[[nodiscard]] inline HexCellSample sampleHexLattice2D(const math::vec2& p,
                                                      float hexRadius) noexcept {
    const float R = std::max(1.0e-5f, hexRadius);
    constexpr float kSqrt3 = 1.7320508075688772f;

    // Convert Cartesian (x, y) -> fractional axial (q, r) for flat-top hexes:
    const float qf = (2.0f / 3.0f) * p.x / R;
    const float rf = (-1.0f / 3.0f * p.x + (kSqrt3 / 3.0f) * p.y) / R;
    const float sf = -qf - rf;

    float rq = std::round(qf);
    float rr = std::round(rf);
    float rs = std::round(sf);

    const float dq = std::abs(rq - qf);
    const float dr = std::abs(rr - rf);
    const float ds = std::abs(rs - sf);

    if (dq > dr && dq > ds) {
        rq = -rr - rs;
    } else if (dr > ds) {
        rr = -rq - rs;
    }

    const auto q = static_cast<std::int32_t>(rq);
    const auto r = static_cast<std::int32_t>(rr);
    const math::vec2 center{
        R * 1.5f * static_cast<float>(q),
        R * kSqrt3 * (static_cast<float>(r) + 0.5f * static_cast<float>(q))
    };
    const math::vec2 local = p - center;
    const float apothem = R * (0.5f * kSqrt3);

    // Exact distance to flat-top hexagon edges from local coordinates:
    const math::vec2 al = glm::abs(local);
    const float hexMetric = std::max(al.y, al.x * (0.5f * kSqrt3) + al.y * 0.5f);
    const float edgeDist = apothem - hexMetric;

    return HexCellSample{
        .axial = {q, r},
        .cellCenter = center,
        .localPos = local,
        .edgeDistance = edgeDist,
        .radialApothem = apothem,
    };
}

// Traditional Japanese *Kumiko* *Asanoha* (hemp-leaf 6-fold star) fretwork SDF:
// Combines the outer hexagonal frame ribs with the 6-fold internal star ribs
// and sub-triangle bisectors. Returns signed distance to the nearest wooden rib
// (< 0 inside timber rib of half-width `ribHalfWidth`, > 0 inside open cell!).
[[nodiscard]] inline float sdfKumikoAsanoha2D(const HexCellSample& hex,
                                              float hexRadius,
                                              float ribHalfWidth) noexcept {
    // 1. Distance to outer hex border rib:
    const float dFrame = hex.edgeDistance - ribHalfWidth;

    // 2. Fold local Pos into 6-fold D_6 fundamental triangle [0, pi/6]:
    const math::vec2 folded = foldDihedral2D(hex.localPos, 6u);
    // Radial spoke from hex center to vertex along angle 0:
    const float dSpoke = std::abs(folded.y) - ribHalfWidth * 0.78f;

    // Internal Asanoha star bisector connecting hex center/vertices to edge midpoint:
    constexpr float kSqrt3 = 1.7320508075688772f;
    const math::vec2 vCorner{hexRadius, 0.0f};
    const math::vec2 vBary{hexRadius * 0.5f, hexRadius * (0.5f / kSqrt3)};
    const math::vec2 vOrigin{0.0f, 0.0f};
    const math::vec2 vEdgeMid{hexRadius * 0.75f, hexRadius * (0.25f * kSqrt3)};

    const float dStarA = sdfSegment2D(folded, vOrigin, vBary).distance - ribHalfWidth * 0.65f;
    const float dStarB = sdfSegment2D(folded, vCorner, vBary).distance - ribHalfWidth * 0.65f;
    const float dStarC = sdfSegment2D(folded, vEdgeMid, vBary).distance - ribHalfWidth * 0.65f;

    return std::min({dFrame, dSpoke, dStarA, dStarB, dStarC});
}

[[nodiscard]] inline float sdfKumikoAsanoha2D(const math::vec2& p,
                                              float hexRadius,
                                              float ribHalfWidth) noexcept {
    return sdfKumikoAsanoha2D(sampleHexLattice2D(p, hexRadius), hexRadius, ribHalfWidth);
}

} // namespace mgfx::procedural2B::math2B
