#pragma once

// Saber = a line segment derived from the right-controller grip pose.
// Concept mined from MeTaDoJoXR CombatSweepHelpers (buildCombatSaberSegment):
// blade extends along the grip's forward axis (-Z in OpenXR grip space).

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>

#include "tracking/TrackingPoseMath.h"
#include "gameplay/SaberContactPolicy.h"

namespace mdojo {

struct SaberSegment {
    glm::vec3 base{0.0f};  // segment start; SaberController uses the physical emitter
    glm::vec3 tip{0.0f};   // base + bladeDir * length
};

inline SaberSegment saberFromPose(const TrackingPose& gripPose, float bladeLength = 0.9f) {
    SaberSegment s;
    s.base = posePosition(gripPose);
    const glm::vec3 bladeDir = poseRotation(gripPose) * glm::vec3(0.0f, 0.0f, -1.0f);
    s.tip  = s.base + bladeDir * bladeLength;
    return s;
}

// Canonical lightsaber blade derived from a controller grip. Unlike the generic
// segment helper above, this explicitly starts at the physical emitter rather
// than at the controller/grip origin. Keeping the emitter offset in gameplay
// geometry makes invisible handle space non-damaging and lets presentation draw
// exactly the same segment that target/combat collision consumes.
inline SaberSegment saberBladeFromGripPose(const TrackingPose& gripPose,
                                           float emitterOffset,
                                           float bladeLength) {
    const glm::vec3 grip = posePosition(gripPose);
    const glm::vec3 bladeDir =
        poseRotation(gripPose) * glm::vec3(0.0f, 0.0f, -1.0f);
    const glm::vec3 emitter = grip + bladeDir * emitterOffset;
    return SaberSegment{emitter, emitter + bladeDir * bladeLength};
}

// ============================================================================
// [EDUCATIONAL: Continuous Swept-Blade Collision Geometry]
// ----------------------------------------------------------------------------
// Mathematical & Physical Motivation:
//   At 72-90 Hz XR frame rates, a fast saber swing (tip speed ~15-25 m/s) can
//   travel 20-35 cm between discrete tracking samples. Testing only the
//   instantaneous segment S(t_k) = [base(t_k), tip(t_k)] against a 3 cm target
//   or projectile would cause severe discrete tunneling (missed hits).
//
// Geometric Hierarchy Implemented Below:
//   1. Point-to-Segment (`segmentPointDistance`):
//      Projects point p onto line a + t*(b - a) and clamps t in [0, 1]:
//        t* = clamp( ((p - a) . (b - a)) / ||b - a||^2, 0, 1 )
//   2. Segment-to-Segment (`segmentSegmentDistance`):
//      Minimizes ||(a_0 + s*d_1) - (b_0 + t*d_2)||^2 over (s, t) in [0, 1]^2
//      by solving the 2x2 Gram system (||d_1||^2 ||d_2||^2 - (d_1 . d_2)^2)
//      and clamping active boundary edges when the unconstrained minimum falls
//      outside the unit square.
//   3. Point-to-Triangle (`pointTriangleDistanceSquared`):
//      Partitions R^3 into 7 barycentric Voronoi feature regions (3 vertices,
//      3 edges, 1 interior face) using dot-product sign tests, avoiding square
//      roots until the final scalar distance comparison.
//   4. Ruled-Surface Sweep (`sweptSegmentPointDistance`):
//      Approximates the bilinear surface swept by [base(t_{k-1}), tip(t_{k-1})]
//      -> [base(t_k), tip(t_k)] as two triangles sharing diagonal
//      (base_{k-1}, tip_k) against stationary targets.
//   5. Spatiotemporal Co-Moving Sweep (`movingPointWithinSweptSegmentRadius`):
//      For moving projectiles/drones P(tau) and moving blades S(tau) with
//      tau in [0, 1], spatial overlap alone is insufficient (two paths crossing
//      the same point at different timestau_1 != tau_2 must NOT collide).
//      Subdivides tau in [0, 1] adaptively by relative travel ||Delta P|| +
//      ||Delta S|| so every substep advances by at most 0.1 * r.
// ============================================================================

// Distance from a point to a segment (classic closest-point clamp).
inline float segmentPointDistance(const SaberSegment& s, const glm::vec3& p) {
    const glm::vec3 ab = s.tip - s.base;
    const float len2 = glm::dot(ab, ab);
    const float t = (len2 > 1e-8f)
        ? glm::clamp(glm::dot(p - s.base, ab) / len2, 0.0f, 1.0f)
        : 0.0f;
    return glm::length(p - (s.base + ab * t));
}

// Distance between two bounded segments. Combat uses this for continuous
// bolt-path checks against a blade/capsule rather than asking only where a
// projectile happened to land at the end of the frame.
inline float segmentSegmentDistance(const SaberSegment& a, const SaberSegment& b) {
    constexpr float kEpsilon = 1.0e-8f;

    const glm::vec3 d1 = a.tip - a.base;
    const glm::vec3 d2 = b.tip - b.base;
    const glm::vec3 r = a.base - b.base;
    const float aLen2 = glm::dot(d1, d1);
    const float eLen2 = glm::dot(d2, d2);
    const float f = glm::dot(d2, r);

    float s = 0.0f;
    float t = 0.0f;

    if (aLen2 <= kEpsilon && eLen2 <= kEpsilon) {
        return glm::length(a.base - b.base);
    }

    if (aLen2 <= kEpsilon) {
        t = glm::clamp(f / eLen2, 0.0f, 1.0f);
    } else {
        const float c = glm::dot(d1, r);
        if (eLen2 <= kEpsilon) {
            s = glm::clamp(-c / aLen2, 0.0f, 1.0f);
        } else {
            const float bDot = glm::dot(d1, d2);
            const float denom = aLen2 * eLen2 - bDot * bDot;
            if (denom > kEpsilon) {
                s = glm::clamp((bDot * f - c * eLen2) / denom, 0.0f, 1.0f);
            }

            t = (bDot * s + f) / eLen2;
            if (t < 0.0f) {
                t = 0.0f;
                s = glm::clamp(-c / aLen2, 0.0f, 1.0f);
            } else if (t > 1.0f) {
                t = 1.0f;
                s = glm::clamp((bDot - c) / aLen2, 0.0f, 1.0f);
            }
        }
    }

    const glm::vec3 closestA = a.base + d1 * s;
    const glm::vec3 closestB = b.base + d2 * t;
    return glm::length(closestA - closestB);
}

// Squared distance from a point to a triangle. This is the bounded geometric
// primitive used by the inter-frame saber sweep below; keeping it here avoids
// making gameplay collision depend on renderer trail geometry.
inline float pointTriangleDistanceSquared(const glm::vec3& p,
                                          const glm::vec3& a,
                                          const glm::vec3& b,
                                          const glm::vec3& c) {
    const glm::vec3 ab = b - a;
    const glm::vec3 ac = c - a;
    const glm::vec3 ap = p - a;
    const float d1 = glm::dot(ab, ap);
    const float d2 = glm::dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return glm::dot(ap, ap);

    const glm::vec3 bp = p - b;
    const float d3 = glm::dot(ab, bp);
    const float d4 = glm::dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return glm::dot(bp, bp);

    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        const float v = d1 / (d1 - d3);
        const glm::vec3 closest = a + v * ab;
        const glm::vec3 delta = p - closest;
        return glm::dot(delta, delta);
    }

    const glm::vec3 cp = p - c;
    const float d5 = glm::dot(ab, cp);
    const float d6 = glm::dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return glm::dot(cp, cp);

    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        const float w = d2 / (d2 - d6);
        const glm::vec3 closest = a + w * ac;
        const glm::vec3 delta = p - closest;
        return glm::dot(delta, delta);
    }

    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        const glm::vec3 bc = c - b;
        const float w = (d4 - d3) /
                        ((d4 - d3) + (d5 - d6));
        const glm::vec3 closest = b + w * bc;
        const glm::vec3 delta = p - closest;
        return glm::dot(delta, delta);
    }

    const float denom = va + vb + vc;
    if (denom <= 1.0e-12f) {
        // Degenerate triangle: fall back to its three edges.
        const SaberSegment abSegment{a, b};
        const SaberSegment bcSegment{b, c};
        const SaberSegment caSegment{c, a};
        const float dab = segmentPointDistance(abSegment, p);
        const float dbc = segmentPointDistance(bcSegment, p);
        const float dca = segmentPointDistance(caSegment, p);
        const float d = glm::min(dab, glm::min(dbc, dca));
        return d * d;
    }

    const float invDenom = 1.0f / denom;
    const float v = vb * invDenom;
    const float w = vc * invDenom;
    const glm::vec3 closest = a + ab * v + ac * w;
    const glm::vec3 delta = p - closest;
    return glm::dot(delta, delta);
}

// Distance from a point to the bounded ruled surface swept between two blade
// segments. At headset cadence the two triangles are a robust conservative
// approximation of the blade's continuous motion and close the common
// tunnelling gap where a fast cut crosses a target between samples.
inline float sweptSegmentPointDistance(const SaberSegment& previous,
                                       const SaberSegment& current,
                                       const glm::vec3& p) {
    float distance = glm::min(segmentPointDistance(previous, p),
                              segmentPointDistance(current, p));

    const float tri0 = pointTriangleDistanceSquared(
        p, previous.base, previous.tip, current.tip);
    const float tri1 = pointTriangleDistanceSquared(
        p, previous.base, current.tip, current.base);
    distance = glm::min(distance, std::sqrt(glm::min(tri0, tri1)));
    return distance;
}

inline SaberSegment interpolateSaberSegment(const SaberSegment& previous,
                                            const SaberSegment& current,
                                            float t) {
    return SaberSegment{
        glm::mix(previous.base, current.base, t),
        glm::mix(previous.tip, current.tip, t),
    };
}

// Time-aligned collision between a linearly moving point (for example a bolt
// or lunging drone centre) and the blade moving between two accepted tracking
// samples. A pure spatial swept surface is intentionally not used here: two
// paths that cross the same place at different times should not become a hit.
//
// The bounded adaptive sampling density is based on an upper bound for the
// relative travel during this one canonical frame. At the current combat
// radii this yields several samples even for ordinary Quest hand motion while
// remaining tiny compared with rendering cost. The helper allocates nothing
// and is deterministic for replay/current-rule evaluation.
inline bool movingPointWithinSweptSegmentRadius(const SaberSegment& previous,
                                                const SaberSegment& current,
                                                const glm::vec3& pointStart,
                                                const glm::vec3& pointEnd,
                                                float radius) {
    if (radius < 0.0f) return false;

    const float pointTravel = glm::length(pointEnd - pointStart);
    const float bladeTravel = glm::max(glm::length(current.base - previous.base),
                                       glm::length(current.tip - previous.tip));
    const float relativeTravel = pointTravel + bladeTravel;

    constexpr int kMaxIntervals = 16;
    const float targetStep = glm::max(0.005f, radius * 0.10f);
    const int intervals = std::clamp(
        static_cast<int>(std::ceil(relativeTravel / targetStep)), 1, kMaxIntervals);

    for (int i = 0; i <= intervals; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(intervals);
        const SaberSegment blade = interpolateSaberSegment(previous, current, t);
        const glm::vec3 point = glm::mix(pointStart, pointEnd, t);
        if (segmentPointDistance(blade, point) <= radius) return true;
    }
    return false;
}

}  // namespace mdojo
