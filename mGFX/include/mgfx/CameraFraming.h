#pragma once

#include "mgfx/Camera.h"
#include "mgfx/math/Projection.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace mgfx {

// Frame a sphere in a symmetric perspective view of the caller's aspect.
// Padding scales the radius and must be at least one. The camera's viewing
// direction, up, vertical FOV and XR transform are retained; near and far are
// replaced with positive outward-rounded planes enclosing the padded sphere.
// Inputs outside the desktop view's FOV/aspect limits, invalid geometry or
// orientation, and results that cannot survive float precision or view-packer
// limits return nullopt. No orthographic or asymmetric XR policy is implied.
[[nodiscard]] inline std::optional<Camera> fitCameraToSphere(
    const Camera& camera, const math::BoundingSphere& bounds,
    float aspect, float padding = 1.1f) noexcept {
    const auto finiteVec = [](const math::vec3& value) noexcept {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    };
    constexpr double minUpSine = 1.0e-6;
    constexpr double minDirectionDot = 1.0 - 1.0e-6;
    constexpr double floatMax = std::numeric_limits<float>::max();
    if (!finiteVec(camera.eye) || !finiteVec(camera.target) || !finiteVec(camera.up) ||
        !finiteVec(bounds.center) || !std::isfinite(bounds.radius) || bounds.radius <= 0.0f ||
        !std::isfinite(aspect) || aspect <= pbr::kMinCameraAspect ||
        !std::isfinite(padding) || padding < 1.0f || !std::isfinite(camera.fovYRad) ||
        camera.fovYRad < pbr::kMinCameraFovYRad || camera.fovYRad > pbr::kMaxCameraFovYRad) {
        return std::nullopt;
    }

    const glm::dvec3 direction = glm::dvec3(camera.eye) - glm::dvec3(camera.target);
    const glm::dvec3 up(camera.up);
    const double directionLength = glm::length(direction);
    const double upLength = glm::length(up);
    if (!(directionLength > 0.0) || !(upLength > 0.0)) return std::nullopt;
    const glm::dvec3 unitDirection = direction / directionLength;
    const glm::dvec3 unitUp = up / upLength;
    if (glm::length(glm::cross(unitDirection, unitUp)) <= minUpSine) return std::nullopt;

    const double radius = static_cast<double>(bounds.radius) * padding;
    const double halfY = static_cast<double>(camera.fovYRad) * 0.5;
    const double halfX = std::atan(std::tan(halfY) * static_cast<double>(aspect));
    const double sine = std::sin(std::min(halfX, halfY));
    const double requiredDistance = radius / sine;
    // Leave room for float narrowing; verify the actual narrowed result below.
    const double minimumDistance = std::max({requiredDistance,
        radius + static_cast<double>(pbr::kMinCameraNearPlane),
        std::sqrt(static_cast<double>(pbr::kMinCameraViewLengthSquared))});
    const double desiredDistance = minimumDistance *
        (1.0 + 32.0 * static_cast<double>(std::numeric_limits<float>::epsilon()));
    if (!(sine > 0.0) || !std::isfinite(desiredDistance)) return std::nullopt;
    const glm::dvec3 desiredEye = glm::dvec3(bounds.center) + unitDirection * desiredDistance;
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(desiredEye[i]) || std::abs(desiredEye[i]) > floatMax)
            return std::nullopt;
    }

    Camera result = camera;
    result.target = bounds.center;
    result.eye = math::vec3(desiredEye);
    const glm::dvec3 actualDirection = glm::dvec3(result.eye) - glm::dvec3(result.target);
    const double actualDistance = glm::length(actualDirection);
    if (!std::isfinite(actualDistance) || actualDistance < requiredDistance ||
        !(actualDistance > radius)) return std::nullopt;
    const glm::dvec3 actualUnit = actualDirection / actualDistance;
    if (glm::dot(actualUnit, unitDirection) < minDirectionDot ||
        glm::length(glm::cross(actualUnit, unitUp)) <= minUpSine) return std::nullopt;

    // Match the float operations and up-vector admission in desktop view packing;
    // otherwise its fallback could silently change the intended camera basis.
    const math::vec3 view = result.target - result.eye;
    const float viewLengthSquared = glm::dot(view, view);
    const float upLengthSquared = camera.up.x * camera.up.x +
        camera.up.y * camera.up.y + camera.up.z * camera.up.z;
    if (!std::isfinite(viewLengthSquared) ||
        !(viewLengthSquared > pbr::kMinCameraViewLengthSquared) ||
        !(upLengthSquared > 1e-8f) || !(upLengthSquared < 1e30f)) return std::nullopt;
    const math::vec3 viewUnit = view / std::sqrt(viewLengthSquared);
    const math::vec3 packedUp = camera.up * (1.0f / std::sqrt(upLengthSquared));
    if (std::abs(glm::dot(viewUnit, packedUp)) > 0.999f) return std::nullopt;

    const double front = actualDistance - radius;
    const double back = actualDistance + radius;
    if (!(front > 0.0) || !std::isfinite(back) || back > floatMax) return std::nullopt;
    result.znear = std::nextafter(static_cast<float>(front), 0.0f);
    result.zfar = std::nextafter(static_cast<float>(back), std::numeric_limits<float>::infinity());
    const float minFar = result.znear + pbr::kMinCameraClipSeparation;
    result.zfar = std::max(result.zfar, minFar);
    if (result.znear < pbr::kMinCameraNearPlane || !std::isfinite(result.zfar) ||
        static_cast<double>(result.znear) >= front || static_cast<double>(result.zfar) <= back)
        return std::nullopt;
    // The view packer replaces a nonfinite view-projection with identity.
    // Reject such a fit instead of silently losing framing at extreme scales.
    const auto projection = math::perspectiveVk(result.fovYRad, aspect, result.znear, result.zfar);
    const auto viewMatrix = math::lookAt(result.eye, result.target, packedUp);
    const auto viewProjection = projection * viewMatrix;
    for (int col = 0; col < 4; ++col) for (int row = 0; row < 4; ++row) {
        if (!std::isfinite(projection[col][row]) || !std::isfinite(viewMatrix[col][row]) ||
            !std::isfinite(viewProjection[col][row])) return std::nullopt;
    }
    const float determinant = glm::determinant(viewProjection);
    if (!std::isfinite(determinant) || std::abs(determinant) < pbr::kMinCameraMatrixDeterminant)
        return std::nullopt;
    const auto inverseViewProjection = glm::inverse(viewProjection);
    for (int col = 0; col < 4; ++col) for (int row = 0; row < 4; ++row) {
        if (!std::isfinite(inverseViewProjection[col][row])) return std::nullopt;
    }
    return result;
}

} // namespace mgfx
