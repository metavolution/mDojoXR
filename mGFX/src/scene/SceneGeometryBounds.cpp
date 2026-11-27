#include "mgfx/scene/SceneGeometryBounds.h"

#include "SceneGeometryTraversal.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace mgfx::scene {

math::BoundingSphere SceneGeometryBounds::boundingSphere() const noexcept {
    const math::BoundingSphere unavailable{math::vec3(0.0f), std::numeric_limits<float>::infinity()};
    if (!detail::geometryFinitePosition(minimum) || !detail::geometryFinitePosition(maximum)) return unavailable;
    math::BoundingSphere sphere{};
    double squared = 0.0;
    unsigned nonzeroExtents = 0;
    for (int axis = 0; axis < 3; ++axis) {
        const double low = minimum[axis];
        const double high = maximum[axis];
        if (low > high) return unavailable;
        sphere.center[axis] = static_cast<float>(low + (high - low) * 0.5);
        const double center = sphere.center[axis];
        const double extent = std::max(center - low, high - center);
        squared += extent * extent;
        nonzeroExtents += extent != 0.0;
    }
    const double radius = std::sqrt(squared) * (nonzeroExtents > 1
        ? 1.0 + 16.0 * std::numeric_limits<double>::epsilon() : 1.0);
    if (!std::isfinite(radius) || radius > std::numeric_limits<float>::max()) return unavailable;
    sphere.radius = detail::geometryOutward(radius, false);
    return std::isfinite(sphere.radius) ? sphere : unavailable;
}

std::expected<std::optional<SceneGeometryBounds>, SceneGeometryBoundsError>
measureSceneGeometryBounds(const Scene& scene, const math::mat4& placement,
                           std::size_t maxTransformedVertices) noexcept {
    detail::SceneGeometryBoundsAccumulator bounds;
    const auto visited = detail::visitSceneGeometry(scene, placement, maxTransformedVertices,
        [&](const detail::TransformedGeometryPoint& point) noexcept {
            bounds.add(point);
        });
    if (!visited) return std::unexpected(visited.error());
    return bounds.result();
}

} // namespace mgfx::scene
