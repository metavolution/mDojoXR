#pragma once

// Conservative bounds for presentation-owned instance batches. The caller
// retains the geometry and submission; this helper owns only numeric admission.

#include <algorithm>
#include <cmath>
#include <limits>

#include "mgfx/math/Types.h"

namespace mdojo {

// Aggregate a conservative sphere for the bounded, instanced visual batches.
// Calculate extents in double precision: float center +/- radius can round
// inward, and even finite float endpoints can overflow during subtraction.
struct AnalyticalBoundsAccumulator {
    glm::dvec3 aabbMin{0.0};
    glm::dvec3 aabbMax{0.0};
    bool hasAny = false;
    bool invalid = false;

    void includeSphere(const mgfx::math::vec3& center, float radius) noexcept {
        includeSegment(center, center, radius);
    }

    void includeSegment(const mgfx::math::vec3& base,
                        const mgfx::math::vec3& tip,
                        float radius) noexcept {
        if (!std::isfinite(radius) || !std::isfinite(base.x) ||
            !std::isfinite(base.y) || !std::isfinite(base.z) ||
            !std::isfinite(tip.x) || !std::isfinite(tip.y) ||
            !std::isfinite(tip.z)) {
            invalid = true;
            return;
        }
        const double r = std::max(static_cast<double>(radius), 0.0);
        const glm::dvec3 a(base), b(tip);
        glm::dvec3 lo = glm::min(a, b) - glm::dvec3(r);
        glm::dvec3 hi = glm::max(a, b) + glm::dvec3(r);
        // Even doubles can lose a small radius beside a very large float
        // coordinate. Expand each computed endpoint by one representable
        // double so the aggregate never silently drops that radius.
        if (r > 0.0) {
            constexpr double infinity = std::numeric_limits<double>::infinity();
            for (int axis = 0; axis < 3; ++axis) {
                lo[axis] = std::nextafter(lo[axis], -infinity);
                hi[axis] = std::nextafter(hi[axis], infinity);
            }
        }
        if (!hasAny) {
            aabbMin = lo;
            aabbMax = hi;
            hasAny = true;
        } else {
            aabbMin = glm::min(aabbMin, lo);
            aabbMax = glm::max(aabbMax, hi);
        }
    }

    [[nodiscard]] mgfx::math::BoundingSphere finish() const noexcept {
        // An unavailable bound disables culling; never let a malformed member
        // be hidden by an otherwise valid member of the same draw batch.
        const mgfx::math::BoundingSphere unavailable{
            mgfx::math::vec3(0.0f), std::numeric_limits<float>::infinity()};
        if (invalid) return unavailable;
        if (!hasAny) return {};

        const glm::dvec3 midpoint = (aabbMin + aabbMax) * 0.5;
        constexpr double maxFloat = std::numeric_limits<float>::max();
        for (int axis = 0; axis < 3; ++axis) {
            if (!std::isfinite(midpoint[axis]) || std::abs(midpoint[axis]) > maxFloat)
                return unavailable;
        }
        const mgfx::math::vec3 center(midpoint);
        const glm::dvec3 storedCenter(center);
        // The float center can shift when narrowed. Measure the farthest box
        // corner from that actual center before rounding the radius outward.
        const glm::dvec3 halfExtent = glm::max(storedCenter - aabbMin,
                                                aabbMax - storedCenter);
        constexpr double margin = 1.0 + 16.0 * std::numeric_limits<double>::epsilon();
        const double radius = glm::length(halfExtent) * margin;
        if (!std::isfinite(radius) || radius > std::numeric_limits<float>::max())
            return unavailable;
        float rounded = static_cast<float>(radius);
        if (static_cast<double>(rounded) < radius)
            rounded = std::nextafter(rounded, std::numeric_limits<float>::infinity());
        return {center, rounded};
    }
};

}  // namespace mdojo
