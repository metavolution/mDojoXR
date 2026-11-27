#pragma once

#include "mgfx/pbr/Light.h"

#include <cmath>
#include <limits>

namespace mgfx::pbr {

// Apply a positive uniform scale and translation to one light's spatial data.
// This does not support rotations or shear and is not full light validation.
// On failure the descriptor is unchanged. Radiance and color are not rescaled:
// choosing an intensity policy belongs to the application.
[[nodiscard]] inline bool placeLightUniform(
    LightDescriptor& light, float scale, const math::vec3& translation) noexcept {
    if (!std::isfinite(scale) || !(scale > 0.0f) ||
        !std::isfinite(translation.x) || !std::isfinite(translation.y) ||
        !std::isfinite(translation.z)) return false;

    switch (light.kind) {
        case LightKind::None:
        case LightKind::Directional:
            return true;
        case LightKind::Point:
        case LightKind::Spot:
        case LightKind::AreaRect:
        case LightKind::AreaDisk:
            break;
        default:
            return false;
    }

    constexpr double limit = std::numeric_limits<float>::max();
    math::vec3 position(0.0f);
    for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(light.positionOrDirection[axis])) return false;
        const double value = static_cast<double>(scale) * light.positionOrDirection[axis] + translation[axis];
        if (!std::isfinite(value) || std::abs(value) > limit) return false;
        position[axis] = static_cast<float>(value);
    }
    const auto scaledLength = [scale](float value, float& result) noexcept {
        if (!std::isfinite(value) || value < 0.0f) return false;
        result = value;
        if (value == 0.0f) return true; // Zero range means unlimited; keep it zero.
        const double product = static_cast<double>(scale) * value;
        if (!std::isfinite(product) || product > std::numeric_limits<float>::max()) return false;
        result = static_cast<float>(product);
        return result > 0.0f; // A positive length must not narrow to zero.
    };
    float range = 0.0f, width = 0.0f, height = 0.0f;
    if (!scaledLength(light.rangeMeters, range)) return false;
    if ((light.kind == LightKind::AreaRect || light.kind == LightKind::AreaDisk) &&
        !scaledLength(light.width, width)) return false;
    if (light.kind == LightKind::AreaRect && !scaledLength(light.height, height)) return false;

    light.positionOrDirection = position;
    light.rangeMeters = range;
    if (light.kind == LightKind::AreaRect || light.kind == LightKind::AreaDisk) light.width = width;
    if (light.kind == LightKind::AreaRect) light.height = height;
    return true;
}

} // namespace mgfx::pbr
