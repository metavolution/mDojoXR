#pragma once

#include "mgfx/scene/Scene.h"
#include "mgfx/scene/SceneGeometryBounds.h"

#include <cmath>
#include <limits>
#include <type_traits>

namespace mgfx::scene::detail {

// Shared cold geometry semantics, kept private to scene implementations.
// Position is the double evaluation of the composed float model; minimum and
// maximum also cover addition roundoff for callers constructing bounds.
struct TransformedGeometryPoint {
    glm::dvec3 position{};
    glm::dvec3 minimum{};
    glm::dvec3 maximum{};
};

[[nodiscard]] inline float geometryOutward(double value, bool lower) noexcept {
    float result = static_cast<float>(value);
    if (lower ? static_cast<double>(result) > value : static_cast<double>(result) < value) {
        result = std::nextafter(result, lower ? -std::numeric_limits<float>::infinity()
                                              : std::numeric_limits<float>::infinity());
    }
    return result;
}

// Both bounds queries and asset fitting accumulate the same conservative box.
// Keep actual position variation separate: rounding a point's enclosure can
// give it an apparent extent, which must not turn it into a scalable asset.
class SceneGeometryBoundsAccumulator {
public:
    void add(const TransformedGeometryPoint& point) noexcept {
        minimum_ = glm::min(minimum_, point.minimum);
        maximum_ = glm::max(maximum_, point.maximum);
        if (found_) varied_ = varied_ || point.position != first_;
        else first_ = point.position;
        found_ = true;
    }

    [[nodiscard]] bool hasVariation() const noexcept { return varied_; }

    [[nodiscard]] std::expected<std::optional<SceneGeometryBounds>, SceneGeometryBoundsError>
    result() const noexcept {
        if (!found_) return std::optional<SceneGeometryBounds>{};
        SceneGeometryBounds bounds{};
        for (int axis = 0; axis < 3; ++axis) {
            bounds.minimum[axis] = geometryOutward(minimum_[axis], true);
            bounds.maximum[axis] = geometryOutward(maximum_[axis], false);
            if (!std::isfinite(bounds.minimum[axis]) || !std::isfinite(bounds.maximum[axis]))
                return std::unexpected(SceneGeometryBoundsError::UnrepresentableBounds);
        }
        return std::optional<SceneGeometryBounds>{bounds};
    }

private:
    glm::dvec3 minimum_{std::numeric_limits<double>::infinity()};
    glm::dvec3 maximum_{-std::numeric_limits<double>::infinity()};
    glm::dvec3 first_{};
    bool found_ = false;
    bool varied_ = false;
};

[[nodiscard]] inline bool geometryFiniteAffine(const math::mat4& matrix) noexcept {
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row)
            if (!std::isfinite(matrix[col][row])) return false;
    return matrix[0][3] == 0.0f && matrix[1][3] == 0.0f &&
           matrix[2][3] == 0.0f && matrix[3][3] == 1.0f;
}

[[nodiscard]] inline bool geometryFinitePosition(const math::vec3& value) noexcept {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

// The visitor must only accumulate private scratch state: a late invalid vertex
// can reject traversal after earlier callbacks. Publish results only on success.
// Vertex work is admitted up front; there are no allocations or stored points.
template <typename Visitor>
[[nodiscard]] std::expected<bool, SceneGeometryBoundsError> visitSceneGeometry(
    const Scene& scene, const math::mat4& placement,
    std::size_t maxTransformedVertices, Visitor&& visitor) noexcept {
    static_assert(std::is_nothrow_invocable_r_v<void, Visitor&, const TransformedGeometryPoint&>,
                  "geometry visitors must not throw");
    using Error = SceneGeometryBoundsError;
    if (!geometryFiniteAffine(placement)) return std::unexpected(Error::InvalidTransform);

    // Admit the total work without multiplying until division proves it fits.
    std::size_t remaining = maxTransformedVertices;
    for (const auto& object : scene.objects) {
        if (object.mesh < 0 || static_cast<std::size_t>(object.mesh) >= scene.meshes.size())
            return std::unexpected(Error::InvalidMeshReference);
        if (!geometryFiniteAffine(object.transform)) return std::unexpected(Error::InvalidTransform);
        const std::size_t vertices = scene.meshes[static_cast<std::size_t>(object.mesh)].vertices.size();
        if (vertices == 0) continue;
        const std::size_t instances = !object.instanceAttributes.empty() ? object.instanceAttributes.size()
            : !object.instanceTransforms.empty() ? object.instanceTransforms.size() : 1;
        if (vertices > remaining / instances) return std::unexpected(Error::WorkLimitExceeded);
        remaining -= vertices * instances;
    }

    constexpr double roundoff = 16.0 * std::numeric_limits<double>::epsilon();
    constexpr double limit = std::numeric_limits<float>::max();
    const double infinity = std::numeric_limits<double>::infinity();
    bool found = false;
    for (const auto& object : scene.objects) {
        const auto& vertices = scene.meshes[static_cast<std::size_t>(object.mesh)].vertices;
        if (vertices.empty()) continue;
        const std::size_t instances = !object.instanceAttributes.empty() ? object.instanceAttributes.size()
            : !object.instanceTransforms.empty() ? object.instanceTransforms.size() : 1;
        for (std::size_t i = 0; i < instances; ++i) {
            math::mat4 objectModel = object.transform;
            if (!object.instanceAttributes.empty() || !object.instanceTransforms.empty()) {
                const auto& instance = !object.instanceAttributes.empty()
                    ? object.instanceAttributes[i].model : object.instanceTransforms[i];
                if (!geometryFiniteAffine(instance)) return std::unexpected(Error::InvalidTransform);
                objectModel = object.transform * instance;
                if (!geometryFiniteAffine(objectModel)) return std::unexpected(Error::InvalidTransform);
            }
            const math::mat4 model = placement * objectModel;
            if (!geometryFiniteAffine(model)) return std::unexpected(Error::InvalidTransform);
            for (const auto& vertex : vertices) {
                if (!geometryFinitePosition(vertex.position)) return std::unexpected(Error::NonfinitePosition);
                TransformedGeometryPoint point{};
                for (int axis = 0; axis < 3; ++axis) {
                    // Float products are exact in double. Bound addition error
                    // by magnitude; a single nonzero term needs no inflation.
                    const double terms[] = {
                        static_cast<double>(model[0][axis]) * vertex.position.x,
                        static_cast<double>(model[1][axis]) * vertex.position.y,
                        static_cast<double>(model[2][axis]) * vertex.position.z,
                        static_cast<double>(model[3][axis])};
                    double sum = 0.0, magnitude = 0.0;
                    unsigned nonzero = 0;
                    for (double term : terms) {
                        sum += term;
                        magnitude += std::abs(term);
                        nonzero += term != 0.0;
                    }
                    const double error = nonzero > 1 ? magnitude * roundoff : 0.0;
                    const double a = error ? std::nextafter(sum - error, -infinity) : sum;
                    const double b = error ? std::nextafter(sum + error, infinity) : sum;
                    if (!std::isfinite(a) || !std::isfinite(b) || a < -limit || b > limit)
                        return std::unexpected(Error::UnrepresentableBounds);
                    point.position[axis] = sum;
                    point.minimum[axis] = a;
                    point.maximum[axis] = b;
                }
                visitor(point);
                found = true;
            }
        }
    }
    return found;
}

} // namespace mgfx::scene::detail
