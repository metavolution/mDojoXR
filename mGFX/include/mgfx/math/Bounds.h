// Small, reusable bounding-volume operations used by submission and culling.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "mgfx/math/AffineSphereTransform.h"
#include "mgfx/math/Types.h"

namespace mgfx::math {

[[nodiscard]] inline BoundingSphere transformBoundingSphere(
    const BoundingSphere& sphere,
    const mat4& transform) noexcept {
    // Max column length is not an upper bound on affine stretch under shear.
    // Reuse the same conservative math as group bounds and cold chunk adoption.
    const AffineSphereTransform prepared(transform);
    BoundingSphere transformed{};
    if (prepared.tryTransform(sphere, transformed)) return transformed;

    // This source-level failure must survive later sphere unions. A zero-radius
    // point could be absorbed by a valid sibling and incorrectly regain culling
    // trust. Adoption rejects this nonfinite radius; frame classification turns
    // it into its existing untrusted/direct-fallback state.
    return {vec3(0.0f), std::numeric_limits<float>::infinity()};
}

// Compact instances use translation + signed uniform scale. Reuse the shared
// affine policy so center narrowing and radius rounding cannot lose coverage.
[[nodiscard]] inline BoundingSphere transformBoundingSphereUniform(
    const BoundingSphere& sphere,
    const vec3& translation,
    float scale) noexcept {
    mat4 model(1.0f);
    model[0][0] = scale;
    model[1][1] = scale;
    model[2][2] = scale;
    model[3] = vec4(translation, 1.0f);
    const BoundingSphere transformed = transformBoundingSphere(sphere, model);
    // After successful input validation a zero scale is exactly the supplied
    // float translation. Keep its zero-radius/direct policy rather than granting
    // culling eligibility from the general affine helper's roundoff allowance.
    if (scale == 0.0f && std::isfinite(transformed.radius)) {
        return {translation, 0.0f};
    }
    return transformed;
}

// Conservative host-side displacement bounds matching `sampleWindFrame`
// in `shaders/lib/wind_frame.glsl`:
//   horizontal sway: |dir * sin(phase) * 0.10 * max(localY, 0) * speed| <= 0.10 * pivot * speed
//   vertical bob:    |cos(2.5 * phase) * 0.02 * max(localY, 0) * speed| <= 0.02 * pivot * speed
// Total Euclidean displacement is strictly bounded by `0.12 * max(localY, 0) * speed`.
// With bounded gusts, amplitude is at most 2.25 and the added lean is at
// most 0.09, so the world-space displacement is bounded by
// `(0.10 * 2.25 + 0.09 + 0.02) * max(localY, 0) * speed`, or 0.335 times
// the positive local height and speed. Wind displacement is in world units.
enum class FoliageWindMode { SwayOnly, Gusts };

inline constexpr float kFoliageWindHorizontalScale = 0.10f;
inline constexpr float kFoliageWindVerticalScale = 0.02f;
inline constexpr float kFoliageWindTotalDisplacementScale =
    kFoliageWindHorizontalScale + kFoliageWindVerticalScale;
inline constexpr float kFoliageWindGustAmplitudeMax = 2.25f;
inline constexpr float kFoliageWindGustLeanScale = 0.09f;
inline constexpr float kFoliageWindGustTotalDisplacementScale =
    kFoliageWindHorizontalScale * kFoliageWindGustAmplitudeMax +
    kFoliageWindGustLeanScale + kFoliageWindVerticalScale;
inline constexpr float kMaxAdmittedWindSpeed = 6.0f;

namespace bounds_detail {

inline constexpr double kWindRoundoff =
    16.0 * std::numeric_limits<double>::epsilon();
// The shader evaluates gust and displacement terms in float, including
// direction normalization and several products and additions. Leave 32 float
// epsilons of relative headroom beyond the ideal triangle bound.
inline constexpr double kWindShaderRoundoff =
    32.0 * std::numeric_limits<float>::epsilon();

// Preserve positive margins even below float precision/range. An unavailable
// result must never become zero displacement and regain culling trust.
[[nodiscard]] inline float outwardFoliageRadius(double radius) noexcept {
    if (!std::isfinite(radius) || radius < 0.0 ||
        radius > std::numeric_limits<float>::max()) {
        return std::numeric_limits<float>::infinity();
    }
    float result = static_cast<float>(radius);
    if (static_cast<double>(result) < radius) {
        result = std::nextafter(result, std::numeric_limits<float>::infinity());
    }
    return result;
}

[[nodiscard]] inline float foliageWindRadiusMargin(
    double maxLocalPositiveY,
    float maxAdmittedWindSpeed,
    FoliageWindMode mode) noexcept {
    if (!std::isfinite(maxLocalPositiveY) ||
        !std::isfinite(maxAdmittedWindSpeed) || maxAdmittedWindSpeed < 0.0f) {
        return std::numeric_limits<float>::infinity();
    }
    float scale = 0.0f;
    switch (mode) {
        case FoliageWindMode::SwayOnly: scale = kFoliageWindTotalDisplacementScale; break;
        case FoliageWindMode::Gusts: scale = kFoliageWindGustTotalDisplacementScale; break;
        default: return std::numeric_limits<float>::infinity();
    }
    if (maxLocalPositiveY <= 0.0 || maxAdmittedWindSpeed == 0.0f) return 0.0f;
    const double margin = static_cast<double>(scale) *
                          maxLocalPositiveY * static_cast<double>(maxAdmittedWindSpeed);
    return outwardFoliageRadius(margin * (1.0 + kWindShaderRoundoff));
}

[[nodiscard]] inline BoundingSphere addFoliageWindMargin(
    const BoundingSphere& sphere,
    double margin) noexcept {
    if (!std::isfinite(sphere.center.x) || !std::isfinite(sphere.center.y) ||
        !std::isfinite(sphere.center.z) || !std::isfinite(sphere.radius) ||
        sphere.radius < 0.0f || !std::isfinite(margin) || margin < 0.0) {
        return {vec3(0.0f), std::numeric_limits<float>::infinity()};
    }
    if (margin == 0.0) return sphere;
    const float radius = outwardFoliageRadius(
        (static_cast<double>(sphere.radius) + margin) * (1.0 + kWindRoundoff));
    if (!std::isfinite(radius)) {
        return {vec3(0.0f), std::numeric_limits<float>::infinity()};
    }
    return {sphere.center, radius};
}

} // namespace bounds_detail

[[nodiscard]] inline float computeFoliageWindRadiusMargin(
    float maxLocalPositiveY,
    float maxAdmittedWindSpeed = kMaxAdmittedWindSpeed,
    FoliageWindMode mode = FoliageWindMode::Gusts) noexcept {
    return bounds_detail::foliageWindRadiusMargin(
        static_cast<double>(maxLocalPositiveY), maxAdmittedWindSpeed, mode);
}

[[nodiscard]] inline float computeFoliageWindRadiusMargin(
    const BoundingSphere& localSphere,
    float maxAdmittedWindSpeed = kMaxAdmittedWindSpeed,
    FoliageWindMode mode = FoliageWindMode::Gusts) noexcept {
    if (!std::isfinite(localSphere.center.x) || !std::isfinite(localSphere.center.y) ||
        !std::isfinite(localSphere.center.z) || !std::isfinite(localSphere.radius) ||
        localSphere.radius < 0.0f) {
        return std::numeric_limits<float>::infinity();
    }
    // Keep the height sum in double: it may exceed float range while the
    // resulting displacement still fits. The margin includes its roundoff.
    const double maxLocalPositiveY = std::max(
        0.0, static_cast<double>(localSphere.center.y) +
                 static_cast<double>(localSphere.radius));
    return bounds_detail::foliageWindRadiusMargin(maxLocalPositiveY, maxAdmittedWindSpeed, mode);
}

// Add a precomputed world-space allowance with outward rounding. Invalid or
// unavailable inputs propagate as an untrusted sphere.
[[nodiscard]] inline BoundingSphere expandBoundingSphereForWindSway(
    const BoundingSphere& sphere,
    float worldRadiusMargin) noexcept {
    return bounds_detail::addFoliageWindMargin(sphere, worldRadiusMargin);
}

// Ordinary chunk draws retain mesh-local bounds until frame classification.
// Inflate locally enough that the later affine radius covers world-space wind.
[[nodiscard]] inline BoundingSphere expandBoundingSphereForWorldSpaceWindSway(
    const BoundingSphere& localSphere,
    const mat4& groupTransform,
    float maxAdmittedWindSpeed = kMaxAdmittedWindSpeed,
    FoliageWindMode mode = FoliageWindMode::Gusts) noexcept {
    const float margin = computeFoliageWindRadiusMargin(localSphere, maxAdmittedWindSpeed, mode);
    if (!std::isfinite(margin)) {
        return {vec3(0.0f), std::numeric_limits<float>::infinity()};
    }
    if (margin == 0.0f) return localSphere;

    double maxColumnLengthSquared = 0.0;
    for (int column = 0; column < 3; ++column) {
        double lengthSquared = 0.0;
        for (int row = 0; row < 3; ++row) {
            const double component = static_cast<double>(groupTransform[column][row]);
            if (!std::isfinite(component)) {
                return {vec3(0.0f), std::numeric_limits<float>::infinity()};
            }
            lengthSquared += component * component;
        }
        maxColumnLengthSquared = std::max(maxColumnLengthSquared, lengthSquared);
    }
    // A column norm LOWER bounds ||A||2. Deflate the computed value so division
    // cannot underinflate; the existing affine helper supplies the UPPER bound
    // during classification. A zero map cannot represent world wind locally.
    const double scaleLower = std::sqrt(maxColumnLengthSquared) *
                              (1.0 - bounds_detail::kWindRoundoff);
    if (scaleLower <= 0.0) {
        return {vec3(0.0f), std::numeric_limits<float>::infinity()};
    }
    const double localMargin = static_cast<double>(margin) / scaleLower;
    // Normal frame admission still owns full affine/translation validation.
    return bounds_detail::addFoliageWindMargin(
        localSphere, localMargin * (1.0 + bounds_detail::kWindRoundoff));
}

[[nodiscard]] inline BoundingSphere transformBoundingSphereWithWindSway(
    const BoundingSphere& localSphere,
    const mat4& transform,
    bool windSway,
    float maxAdmittedWindSpeed = kMaxAdmittedWindSpeed,
    FoliageWindMode mode = FoliageWindMode::Gusts) noexcept {
    const BoundingSphere out = transformBoundingSphere(localSphere, transform);
    if (!windSway || !std::isfinite(out.radius)) return out;
    return expandBoundingSphereForWindSway(
        out, computeFoliageWindRadiusMargin(localSphere, maxAdmittedWindSpeed, mode));
}

[[nodiscard]] inline BoundingSphere transformBoundingSphereUniformWithWindSway(
    const BoundingSphere& localSphere,
    const vec3& translation,
    float scale,
    bool windSway,
    float maxAdmittedWindSpeed = kMaxAdmittedWindSpeed,
    FoliageWindMode mode = FoliageWindMode::Gusts) noexcept {
    const BoundingSphere out = transformBoundingSphereUniform(localSphere, translation, scale);
    if (!windSway || !std::isfinite(out.radius)) return out;
    // Wind is added in world units after transformation, so signed or zero
    // instance scale cannot shrink its displacement from the original sphere.
    return expandBoundingSphereForWindSway(
        out, computeFoliageWindRadiusMargin(localSphere, maxAdmittedWindSpeed, mode));
}

[[nodiscard]] inline BoundingSphere mergeBoundingSpheres(
    const BoundingSphere& a,
    const BoundingSphere& b) noexcept {
    const auto valid = [](const BoundingSphere& sphere) noexcept {
        return std::isfinite(sphere.center.x) &&
               std::isfinite(sphere.center.y) &&
               std::isfinite(sphere.center.z) &&
               std::isfinite(sphere.radius) && sphere.radius >= 0.0f;
    };
    const BoundingSphere unavailable{
        vec3(0.0f), std::numeric_limits<float>::infinity()};
    // Unavailable is absorbing, not an empty sphere that a sibling may hide.
    if (!valid(a) || !valid(b)) return unavailable;

    constexpr double roundoff = 16.0 * std::numeric_limits<double>::epsilon();
    const auto distanceBound = [](const vec3& from, const vec3& to) noexcept {
        // Convert before subtracting: even finite float endpoints can have a
        // displacement (or squared length) outside the float range.
        const double x = static_cast<double>(to.x) - static_cast<double>(from.x);
        const double y = static_cast<double>(to.y) - static_cast<double>(from.y);
        const double z = static_cast<double>(to.z) - static_cast<double>(from.z);
        return std::sqrt(x * x + y * y + z * z) * (1.0 + roundoff);
    };
    const double distance = distanceBound(a.center, b.center);
    const double radiusA = static_cast<double>(a.radius);
    const double radiusB = static_cast<double>(b.radius);

    // Use an upper distance and a lower radius difference to prove containment.
    // This preserves concentric/contained bounds without accumulating inflation.
    if (radiusA >= radiusB && distance <= (radiusA - radiusB) * (1.0 - roundoff)) {
        return a;
    }
    if (radiusB >= radiusA && distance <= (radiusB - radiusA) * (1.0 - roundoff)) {
        return b;
    }

    // No epsilon shortcut: distinct point spheres also need a nonzero union.
    // This chooses a near-minimal center; the radius is certified separately
    // around the stored float center, so its narrowing cannot lose coverage.
    const double fraction = std::clamp(
        0.5 + 0.5 * ((radiusB - radiusA) / distance), 0.0, 1.0);
    BoundingSphere merged{};
    for (int axis = 0; axis < 3; ++axis) {
        const double from = static_cast<double>(a.center[axis]);
        const double to = static_cast<double>(b.center[axis]);
        const double center = std::clamp(
            from + (to - from) * fraction, std::min(from, to), std::max(from, to));
        merged.center[axis] = static_cast<float>(center);
    }

    // Triangle inequality: each input is enclosed by distance(center, input)
    // plus its radius. Margin the addition, then round outward only if needed.
    const double radius = std::max(
        distanceBound(merged.center, a.center) + radiusA,
        distanceBound(merged.center, b.center) + radiusB) * (1.0 + roundoff);
    if (!std::isfinite(radius) || radius > std::numeric_limits<float>::max()) {
        return unavailable;
    }
    merged.radius = static_cast<float>(radius);
    if (static_cast<double>(merged.radius) < radius) {
        merged.radius = std::nextafter(
            merged.radius, std::numeric_limits<float>::infinity());
    }
    return merged;
}

// For A's 3x3 linear part, the largest eigenvalue of A^T A bounds squared
// stretch. The largest absolute row sum of A^T A bounds that eigenvalue and
// remains tight for axis-aligned scaling, unlike a longest-column estimate
// which underestimates shear. Non-finite transforms deliberately fail open.
[[nodiscard]] inline float linearScaleUpperBound(const mat4& transform) noexcept {
    const vec3 c0(transform[0]);
    const vec3 c1(transform[1]);
    const vec3 c2(transform[2]);
    const float d0 = glm::dot(c0, c0);
    const float d1 = glm::dot(c1, c1);
    const float d2 = glm::dot(c2, c2);
    const float a01 = std::abs(glm::dot(c0, c1));
    const float a02 = std::abs(glm::dot(c0, c2));
    const float a12 = std::abs(glm::dot(c1, c2));
    if (!std::isfinite(d0) || !std::isfinite(d1) || !std::isfinite(d2)
        || !std::isfinite(a01) || !std::isfinite(a02) || !std::isfinite(a12)) {
        return std::numeric_limits<float>::infinity();
    }
    const float maxRow = std::max({d0 + a01 + a02, d1 + a01 + a12, d2 + a02 + a12});
    if (maxRow < std::numeric_limits<float>::min()) {
        // Squared tiny coefficients may underflow or lose relative precision.
        // Three times the largest coefficient is a conservative 3x3 bound.
        const float maxElement = std::max({std::abs(c0.x), std::abs(c0.y), std::abs(c0.z),
                                           std::abs(c1.x), std::abs(c1.y), std::abs(c1.z),
                                           std::abs(c2.x), std::abs(c2.y), std::abs(c2.z)});
        return maxElement * 3.0f;
    }
    // Pad finite rounding error without treating near-unit scales as identity.
    return std::sqrt(maxRow) * 1.000001f;
}

// Callers that already computed this transform's bound can reuse it across
// multiple spheres; the supplied scale must be a conservative upper bound.
[[nodiscard]] inline BoundingSphere transformBoundingSphereWithScale(
    const BoundingSphere& sphere,
    const mat4& transform,
    float maxScale) noexcept {
    const vec3 c0(transform[0]);
    const vec3 c1(transform[1]);
    const vec3 c2(transform[2]);
    const vec3 c3(transform[3]);
    const vec3 center = c0 * sphere.center.x + c1 * sphere.center.y + c2 * sphere.center.z + c3;
    return {center, std::max(sphere.radius, 0.0f) * maxScale};
}

// Expand an aggregate of transformed mesh spheres to contain each transformed
// chunk sphere. The aggregate cannot safely be shrunk: instance scales and
// positions may differ. maxInstanceScale must bound each instance's linear
// stretch, including shear, for both the center offset and radius.
[[nodiscard]] inline BoundingSphere conservativeChunkEnvelope(
    const BoundingSphere& meshLocal,
    const BoundingSphere& meshAggregate,
    float maxInstanceScale,
    const BoundingSphere& chunkLocal) noexcept {
    const float offset = glm::length(chunkLocal.center - meshLocal.center);
    const float localExtra = offset
        + std::max(chunkLocal.radius, 0.0f) - std::max(meshLocal.radius, 0.0f);
    const float expansion = std::max(localExtra, 0.0f) * maxInstanceScale;
    return {meshAggregate.center, meshAggregate.radius + expansion};
}

// Gribb-Hartmann frustum plane extraction from the algebraic rows of a
// Vulkan clip-space (depth [0, 1]) view-projection matrix:
//   planes[0..3] = Left, Right, Bottom, Top
//   planes[4]    = Near (clip.z >= 0)
//   planes[5]    = Far  (clip.z <= clip.w)
[[nodiscard]] inline std::array<vec4, 6> extractFrustumPlanes(const mat4& vp) noexcept {
    const vec4 r0(vp[0][0], vp[1][0], vp[2][0], vp[3][0]);
    const vec4 r1(vp[0][1], vp[1][1], vp[2][1], vp[3][1]);
    const vec4 r2(vp[0][2], vp[1][2], vp[2][2], vp[3][2]);
    const vec4 r3(vp[0][3], vp[1][3], vp[2][3], vp[3][3]);

    std::array<vec4, 6> planes{{
        r3 + r0, // left   : clip.x >= -clip.w
        r3 - r0, // right  : clip.x <=  clip.w
        r3 + r1, // bottom : clip.y >= -clip.w
        r3 - r1, // top    : clip.y <=  clip.w
        r2,      // near   : clip.z >= 0 (Vulkan zero-to-one)
        r3 - r2, // far    : clip.z <=  clip.w
    }};
    for (auto& plane : planes) {
        const float len = glm::length(vec3(plane));
        if (len > 0.0f && std::isfinite(len)) {
            plane /= len;
        }
    }
    return planes;
}

[[nodiscard]] inline bool sphereIntersectsFrustum(
    const BoundingSphere& sphere,
    const std::array<vec4, 6>& planes,
    bool testNearPlane = true) noexcept {
    if (!(sphere.radius >= 0.0f) || !std::isfinite(sphere.radius)
        || !std::isfinite(sphere.center.x)
        || !std::isfinite(sphere.center.y)
        || !std::isfinite(sphere.center.z)) {
        return true;
    }
    for (std::size_t i = 0; i < 6; ++i) {
        if (!testNearPlane && i == 4U) continue;
        const vec4& p = planes[i];
        const float dist = p.x * sphere.center.x + p.y * sphere.center.y
                         + p.z * sphere.center.z + p.w;
        if (dist < -sphere.radius) {
            return false;
        }
    }
    return true;
}

} // namespace mgfx::math
