#pragma once

#include <algorithm>
#include <array>
#include <cmath>

#include "mgfx/vk/Mesh.h"
#include "render/Room01sGlowShape.h"

namespace mdojo {
namespace detail {

// White, straight-alpha ribbon: local Y spans the exact emitter->tip segment.
// Coverage fades across its width and at both ends without a sampled texture.
inline mgfx::vk::Mesh makeRoom01sSaberGlowRibbon(mgfx::vk::Context& context) {
    constexpr std::array x{-1.0f, -0.65f, 0.0f, 0.65f, 1.0f};
    constexpr std::array xAlpha{0.0f, 0.25f, 1.0f, 0.25f, 0.0f};
    constexpr std::array y{0.0f, 0.08f, 0.92f, 1.0f};
    constexpr std::array yAlpha{0.0f, 1.0f, 1.0f, 0.0f};
    std::array<mgfx::vk::Vertex, x.size() * y.size()> vertices{};
    std::array<std::uint32_t, (x.size() - 1) * (y.size() - 1) * 6> indices{};
    for (std::uint32_t row = 0; row < y.size(); ++row) {
        for (std::uint32_t col = 0; col < x.size(); ++col) {
            vertices[row * x.size() + col] = {
                {x[col], y[row], 0}, {0, 0, 1}, {0.5f + 0.5f * x[col], y[row]},
                {1, 1, 1, xAlpha[col] * yAlpha[row]}};
        }
    }
    std::size_t cursor = 0;
    for (std::uint32_t row = 0; row + 1 < y.size(); ++row) {
        for (std::uint32_t col = 0; col + 1 < x.size(); ++col) {
            const auto a = static_cast<std::uint32_t>(row * x.size() + col);
            const auto b = static_cast<std::uint32_t>(a + x.size());
            indices[cursor++] = a;
            indices[cursor++] = a + 1;
            indices[cursor++] = b + 1;
            indices[cursor++] = a;
            indices[cursor++] = b + 1;
            indices[cursor++] = b;
        }
    }
    return mgfx::vk::Mesh(context, vertices.data(), vertices.size(),
                          indices.data(), indices.size());
}

} // namespace detail

struct Room01sSaberGlowProjection {
    mgfx::math::mat4 ribbonModel{1.0f};
    mgfx::math::mat4 capModel{1.0f};
    float ribbonOpacity = 0.0f;
    float capOpacity = 0.0f;
};

// Both eyes receive the same world geometry. The ribbon retains the actual
// segment's depth; flattening its endpoints onto a head-facing plane would
// break near-blade occlusion. A cross-faded radial cap handles end-on views.
inline Room01sSaberGlowProjection room01sSaberGlowProjection(
        const mgfx::math::vec3& base, const mgfx::math::vec3& tip,
        float coreRadius, float desiredRadius, const mgfx::math::vec3& viewer,
        Room01sGlowShape shape = Room01sGlowShape::Reference) noexcept {
    Room01sSaberGlowProjection result;
    const auto finite = [](const mgfx::math::vec3& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    if (!finite(base) || !finite(tip) || !finite(viewer) ||
        !std::isfinite(coreRadius) || !std::isfinite(desiredRadius) ||
        coreRadius < 0.001f || desiredRadius <= coreRadius)
        return result;
    const auto segment = tip - base;
    const float length = glm::length(segment);
    if (!std::isfinite(length) || length < 0.001f) return result;
    const auto axis = segment / length;
    const float along = std::clamp(glm::dot(viewer - base, axis), 0.0f, length);
    const float distance = glm::length(viewer - (base + axis * along));
    if (!std::isfinite(distance) || distance <= coreRadius + 0.15f) return result;

    // Bound width using distance to the *whole* segment, including a 5 cm
    // eye-offset allowance: R/(D-R-e) <= t. Length is canonical, not scaled
    // to meet a fill budget. This is not measured per-eye pixel coverage.
    const auto params = room01sGlowShapeParams(shape);
    const float radius = std::min({desiredRadius, params.saberWorldRadius,
        params.saberTangent * (distance - 0.05f) / (1.0f + params.saberTangent)});
    if (radius <= coreRadius) return result;
    const float opacity = 0.22f *
        std::clamp((distance - coreRadius - 0.15f) / 0.20f, 0.0f, 1.0f) *
        std::clamp((radius / coreRadius - 1.0f) / 0.20f, 0.0f, 1.0f);
    const auto toViewer = viewer - (base + segment * 0.5f);
    const float viewDistance = glm::length(toViewer);
    if (!std::isfinite(viewDistance) || viewDistance < 0.001f) return result;
    const auto side = glm::cross(axis, toViewer / viewDistance);
    const float sideLength = glm::length(side); // sin(angle between blade and view)
    const float ribbonWeight = std::clamp((sideLength - 0.12f) / 0.18f, 0.0f, 1.0f);
    if (ribbonWeight > 0.0f) {
        const auto right = side / sideLength;
        const auto normal = glm::cross(right, axis);
        result.ribbonModel[0] = mgfx::math::vec4(right * radius, 0);
        result.ribbonModel[1] = mgfx::math::vec4(segment, 0);
        result.ribbonModel[2] = mgfx::math::vec4(normal * radius, 0);
        result.ribbonModel[3] = mgfx::math::vec4(base, 1);
        result.ribbonOpacity = opacity * ribbonWeight;
    }
    if (ribbonWeight < 1.0f) {
        // Anchor the cosmetic cap at the nearer canonical endpoint. The opaque
        // core and collision reach stay unchanged; only halo width is added.
        const auto center = glm::dot(viewer - base, viewer - base) <
                            glm::dot(viewer - tip, viewer - tip) ? base : tip;
        const auto normal = glm::normalize(viewer - center);
        const auto hint = std::abs(normal.y) < 0.95f
            ? mgfx::math::vec3(0, 1, 0) : mgfx::math::vec3(1, 0, 0);
        const auto right = glm::normalize(glm::cross(hint, normal));
        const auto up = glm::cross(normal, right);
        result.capModel[0] = mgfx::math::vec4(right * radius, 0);
        result.capModel[1] = mgfx::math::vec4(up * radius, 0);
        result.capModel[2] = mgfx::math::vec4(normal * radius, 0);
        result.capModel[3] = mgfx::math::vec4(center, 1);
        result.capOpacity = opacity * (1.0f - ribbonWeight);
    }
    return result;
}

} // namespace mdojo
