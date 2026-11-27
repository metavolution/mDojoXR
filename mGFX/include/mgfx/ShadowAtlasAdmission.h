#pragma once

#include "mgfx/ShadowPassConfig.h"
#include "mgfx/math/Projection.h"
#include "mgfx/pbr/CameraSnapshot.h"
#include "mgfx/pbr/Light.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace mgfx {

// A frame's extra-atlas admission, separate from directional cascades. Slots
// are in registry order and their array index is the atlas tile index. This
// is admission to owned resources, not evidence of recorded or presented work.
// Unsupported kinds are counted first; unavailable or capacity-refused
// supported requests are not matrix-validated. Only candidates with an owned
// tile available are checked for invalid inputs and transforms.
struct ShadowAtlasAdmission {
    std::uint32_t requestedCount = 0;
    std::uint32_t unsupportedCount = 0;
    std::uint32_t invalidCount = 0;
    std::uint32_t unavailableCount = 0;
    std::uint32_t capacityRefusedCount = 0;
    std::uint32_t selectedCount = 0;
    std::array<std::uint32_t, pbr::kMaxShadowedLights> selectedSourceSlots = [] {
        std::array<std::uint32_t, pbr::kMaxShadowedLights> slots{};
        slots.fill(std::numeric_limits<std::uint32_t>::max());
        return slots;
    }();
    std::array<math::mat4, pbr::kMaxShadowedLights> matrices{};
};

namespace shadow_atlas_detail {
inline bool finite(const math::vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
inline bool finite(const math::mat4& m) noexcept {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!std::isfinite(m[c][r])) return false;
    return true;
}
inline bool direction(const math::vec3& v) noexcept {
    if (!finite(v)) return false;
    const float lengthSquared = glm::dot(v, v);
    return std::isfinite(lengthSquared) && lengthSquared > math::kEpsilonNormalize;
}
inline bool matrix(const pbr::LightDescriptor& d, const ShadowPassConfig& cfg,
                   math::mat4& result) noexcept {
    if (!std::isfinite(cfg.shadowZNear) || cfg.shadowZNear <= 0.0f) return false;
    if (d.kind == pbr::LightKind::Directional) {
        if (!direction(d.positionOrDirection) || !std::isfinite(cfg.shadowZFar) ||
            cfg.shadowZFar <= cfg.shadowZNear || !std::isfinite(cfg.shadowOrthoHalfExtent) ||
            cfg.shadowOrthoHalfExtent <= 0.0f || !std::isfinite(cfg.shadowCameraDistance) ||
            cfg.shadowCameraDistance <= 0.0f) return false;
        const math::vec3 toLight = -glm::normalize(d.positionOrDirection);
        const math::vec3 eye = toLight * cfg.shadowCameraDistance;
        const math::vec3 up = std::abs(toLight.y) > 0.99f
            ? math::vec3(1.0f, 0.0f, 0.0f) : math::vec3(0.0f, 1.0f, 0.0f);
        const float h = cfg.shadowOrthoHalfExtent;
        result = math::orthoVk(-h, h, -h, h, cfg.shadowZNear, cfg.shadowZFar) *
                 math::lookAt(eye, math::vec3(0.0f), up);
    } else {
        if (!finite(d.positionOrDirection) || !direction(d.spotDirection) ||
            !std::isfinite(d.outerConeRadians) || !std::isfinite(d.rangeMeters) ||
            d.rangeMeters < 0.0f) return false;
        const float far = d.rangeMeters > 0.0f ? d.rangeMeters : cfg.shadowZFar;
        if (!std::isfinite(far) || far <= cfg.shadowZNear) return false;
        const math::vec3 dir = glm::normalize(d.spotDirection);
        const math::vec3 target = d.positionOrDirection + dir;
        if (!finite(target) || !direction(target - d.positionOrDirection)) return false;
        const math::vec3 up = std::abs(dir.y) > 0.99f
            ? math::vec3(1.0f, 0.0f, 0.0f) : math::vec3(0.0f, 1.0f, 0.0f);
        const float fov = std::clamp(2.0f * d.outerConeRadians,
                                     math::radians(2.0f), math::radians(170.0f));
        result = math::perspectiveVk(fov, 1.0f, cfg.shadowZNear, far) *
                 math::lookAt(d.positionOrDirection, target, up);
    }
    if (!finite(result)) return false;
    const float determinant = glm::determinant(result);
    return std::isfinite(determinant) && determinant != 0.0f;
}
} // namespace shadow_atlas_detail

[[nodiscard]] inline ShadowAtlasAdmission admitShadowAtlasLights(
        const pbr::LightSourceRegistry& registry, const ShadowPassConfig& config,
        bool atlasOwned) noexcept {
    ShadowAtlasAdmission out{};
    for (auto& matrix : out.matrices) matrix = math::mat4(1.0f);
    for (std::size_t slot = 0; slot < registry.slots.size(); ++slot) {
        const auto& light = registry.slots[slot];
        if (!light.castsShadow) continue;
        ++out.requestedCount;
        if (light.kind != pbr::LightKind::Directional && light.kind != pbr::LightKind::Spot) {
            ++out.unsupportedCount;
            continue;
        }
        if (!atlasOwned || !config.shadowsEnabled || config.shadowAtlasSize < 2) {
            ++out.unavailableCount;
            continue;
        }
        if (out.selectedCount == pbr::kMaxShadowedLights) {
            ++out.capacityRefusedCount;
            continue;
        }
        math::mat4 matrix(1.0f);
        if (!shadow_atlas_detail::matrix(light, config, matrix)) {
            ++out.invalidCount;
            continue;
        }
        out.selectedSourceSlots[out.selectedCount] = static_cast<std::uint32_t>(slot);
        out.matrices[out.selectedCount++] = matrix;
    }
    return out;
}

} // namespace mgfx
