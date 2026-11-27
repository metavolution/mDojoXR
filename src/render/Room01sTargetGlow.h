#pragma once

// The optimized room's target glow is one bounded alpha disc. Vertex coverage
// replaces texture sampling/extra shells; opaque target depth hides its center.
// One world-space billboard is shared by both eyes, facing the common head pose.
#include <algorithm>
#include <array>
#include <cmath>

#include "mgfx/vk/Mesh.h"
#include "render/DojoFloor.h"
#include "render/Room01sGlowShape.h"

namespace mdojo {

inline constexpr std::size_t kRoom01sTargetGlowLimit = 2;
inline constexpr float kRoom01sTargetAuthoredFloorY = kDojoDeckY;

// Basic encounter placement is a gravity-aligned yaw and translation. The
// cue and the room must use the same world-space height for the authored deck.
[[nodiscard]] inline float room01sTargetFloorWorldY(
    const mgfx::math::mat4& worldFromAuthored) noexcept {
    return kRoom01sTargetAuthoredFloorY + worldFromAuthored[3].y;
}

namespace detail {

inline mgfx::vk::Mesh makeRoom01sTargetGlowMesh(mgfx::vk::Context& context) {
    constexpr std::uint32_t sides = 24;
    constexpr std::array radii{0.55f, 0.80f, 1.0f};
    constexpr std::array opacity{0.80f, 0.20f, 0.0f};
    std::array<mgfx::vk::Vertex, 1 + sides * radii.size()> vertices{};
    std::array<std::uint32_t, sides * 3 + (radii.size() - 1) * sides * 6> indices{};
    vertices[0] = {{0, 0, 0}, {0, 0, 1}, {0.5f, 0.5f}, {1, 1, 1, 1}};
    for (std::uint32_t ring = 0; ring < radii.size(); ++ring) {
        for (std::uint32_t side = 0; side < sides; ++side) {
            const float angle = static_cast<float>(side) * (6.28318530718f / sides);
            const float x = radii[ring] * std::cos(angle);
            const float y = radii[ring] * std::sin(angle);
            vertices[1 + ring * sides + side] = {
                {x, y, 0}, {0, 0, 1}, {0.5f + 0.5f * x, 0.5f + 0.5f * y},
                {1, 1, 1, opacity[ring]}};
        }
    }
    std::size_t cursor = 0;
    for (std::uint32_t side = 0; side < sides; ++side) {
        const auto next = (side + 1) % sides;
        indices[cursor++] = 0;
        indices[cursor++] = 1 + side;
        indices[cursor++] = 1 + next;
        for (std::uint32_t ring = 1; ring < radii.size(); ++ring) {
            const auto inner = 1 + (ring - 1) * sides;
            const auto outer = 1 + ring * sides;
            indices[cursor++] = inner + side;
            indices[cursor++] = outer + side;
            indices[cursor++] = outer + next;
            indices[cursor++] = inner + side;
            indices[cursor++] = outer + next;
            indices[cursor++] = inner + next;
        }
    }
    return mgfx::vk::Mesh(context, vertices.data(), vertices.size(),
                          indices.data(), indices.size());
}

}  // namespace detail

struct Room01sTargetGlowProjection {
    bool visible = false;
    mgfx::math::mat4 model{1.0f};
    float opacityScale = 0.0f;
};

inline Room01sTargetGlowProjection room01sTargetGlowProjection(
        const mgfx::math::vec3& center, float coreRadius, float desiredRadius,
        const mgfx::math::vec3& viewer,
        Room01sGlowShape shape = Room01sGlowShape::Reference) noexcept {
    Room01sTargetGlowProjection result;
    const auto finite = [](const mgfx::math::vec3& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    if (!finite(center) || !finite(viewer) || !std::isfinite(coreRadius) ||
        !std::isfinite(desiredRadius) || coreRadius < 0.001f || desiredRadius <= coreRadius)
        return result;
    const auto toViewer = viewer - center;
    const float distance = glm::length(toViewer);
    if (!std::isfinite(distance) || distance <= coreRadius + 0.15f) return result;

    // R/(D-R-e) <= t => R <= t*(D-e)/(1+t). This conservative view envelope
    // limits angular coverage, including a 5 cm eye-offset allowance. It is a
    // presentation budget, not a substitute for actual headset/FOV validation.
    const auto params = room01sGlowShapeParams(shape);
    const float tangentLimit = params.targetTangent;
    constexpr float eyeAllowance = 0.05f;
    const float worldRadiusLimit = params.targetWorldRadius;
    const float radius = std::min({desiredRadius, worldRadiusLimit,
        tangentLimit * (distance - eyeAllowance) / (1.0f + tangentLimit)});
    if (radius <= coreRadius) return result;
    const float rimFade = std::clamp((radius / coreRadius - 1.0f) / 0.20f, 0.0f, 1.0f);
    const float nearFade = std::clamp((distance - coreRadius - 0.15f) / 0.20f, 0.0f, 1.0f);
    const auto normal = toViewer / distance;
    const auto hint = std::abs(normal.y) < 0.95f
        ? mgfx::math::vec3(0, 1, 0) : mgfx::math::vec3(1, 0, 0);
    const auto right = glm::normalize(glm::cross(hint, normal));
    const auto up = glm::cross(normal, right);
    result.model[0] = mgfx::math::vec4(right * radius, 0);
    result.model[1] = mgfx::math::vec4(up * radius, 0);
    result.model[2] = mgfx::math::vec4(normal * radius, 0);
    result.model[3] = mgfx::math::vec4(center, 1);
    result.opacityScale = rimFade * nearFade;
    result.visible = result.opacityScale > 0.0f;
    return result;
}

// Projects the second bounded target disc slot (within kRoom01sTargetGlowLimit = 2)
// onto the Room01s combat arena floor directly beneath the floating practice
// target. floorY is in the same world coordinates as center, after applying
// the host's room placement. This is a cosmetic cue for unlit floors.
inline Room01sTargetGlowProjection room01sTargetFloorGroundingProjection(
        const mgfx::math::vec3& center, float coreRadius, float desiredRadius,
        Room01sGlowShape shape = Room01sGlowShape::Reference,
        float floorY = kRoom01sTargetAuthoredFloorY) noexcept {
    Room01sTargetGlowProjection result;
    if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z) ||
        !std::isfinite(coreRadius) || !std::isfinite(desiredRadius) || !std::isfinite(floorY) ||
        coreRadius < 0.001f || desiredRadius <= coreRadius) {
        return result;
    }
    const float heightAboveFloor = center.y - floorY;
    if (heightAboveFloor <= coreRadius + 0.02f || heightAboveFloor > 2.60f) {
        return result;
    }
    const auto params = room01sGlowShapeParams(shape);
    const float heightAtten = std::clamp(1.0f - (heightAboveFloor - 0.35f) / 2.0f, 0.25f, 1.0f);
    const float radius = std::min(
        desiredRadius * (0.92f + 0.18f * (1.0f - heightAtten)),
        params.targetWorldRadius);
    if (radius <= coreRadius * 0.5f) return result;

    // Orient the local XY disc horizontally onto the XZ floor with right-handed +Y normal:
    // Local +X -> World +X, Local +Y -> World -Z, Local +Z -> World +Y.
    result.model[0] = mgfx::math::vec4(radius, 0.0f, 0.0f, 0.0f);
    result.model[1] = mgfx::math::vec4(0.0f, 0.0f, -radius, 0.0f);
    result.model[2] = mgfx::math::vec4(0.0f, 1.0f, 0.0f, 0.0f);
    result.model[3] = mgfx::math::vec4(center.x, floorY + 0.004f, center.z, 1.0f);
    result.opacityScale = heightAtten;
    result.visible = result.opacityScale > 0.0f;
    return result;
}

}  // namespace mdojo
