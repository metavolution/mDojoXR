#include "mgfx/math/Bounds.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>

namespace {
using namespace mgfx::math;

// Transform actual surface samples in double precision, independently of the
// production sphere/scale helper. The tolerance covers float center/radius
// rounding; it is much smaller than the missing stretch in the shear regression.
bool containsTransformedSamples(const BoundingSphere& bound, const BoundingSphere& local,
                                const mat4& model, const char* label) {
    const glm::dmat4 transform(model);
    const glm::dvec3 center(local.center);
    const glm::dvec3 boundCenter(bound.center);
    const double tolerance = 4.0 * std::numeric_limits<float>::epsilon()
        * std::max({static_cast<double>(bound.radius), std::abs(boundCenter.x),
                    std::abs(boundCenter.y), std::abs(boundCenter.z), 1.0e-30});
    const auto checkDirection = [&](glm::dvec3 direction) {
        direction = glm::normalize(direction);
        const glm::dvec3 point = glm::dvec3(transform * glm::dvec4(
            center + direction * static_cast<double>(local.radius), 1.0));
        const double distance = glm::length(point - boundCenter);
        if (distance > static_cast<double>(bound.radius) + tolerance) {
            std::cerr << label << " misses transformed surface: distance " << distance
                      << ", radius " << bound.radius << '\n';
            return false;
        }
        return true;
    };
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            for (int z = -1; z <= 1; ++z) {
                if ((x != 0 || y != 0 || z != 0)
                    && !checkDirection(glm::dvec3(x, y, z))) return false;
            }
        }
    }
    // Dominant right-singular direction of [[1, 1], [0, 1]].
    return checkDirection(glm::dvec3(1.0, 1.618033988749895, 0.0));
}

bool containsSphere(const BoundingSphere& outer, const BoundingSphere& inner) {
    return glm::length(glm::dvec3(inner.center) - glm::dvec3(outer.center))
        + static_cast<double>(inner.radius) <= static_cast<double>(outer.radius);
}

float instanceScale(const mat4& model) {
    return linearScaleUpperBound(model);
}

template <std::size_t N>
bool containsEveryInstance(const BoundingSphere& mesh, const BoundingSphere& chunk,
                           const std::array<mat4, N>& instances) {
    BoundingSphere aggregate = transformBoundingSphere(mesh, instances[0]);
    float maxScale = instanceScale(instances[0]);
    for (std::size_t i = 1; i < N; ++i) {
        aggregate = mergeBoundingSpheres(aggregate, transformBoundingSphere(mesh, instances[i]));
        maxScale = std::max(maxScale, instanceScale(instances[i]));
    }
    const BoundingSphere bound = conservativeChunkEnvelope(mesh, aggregate, maxScale, chunk);
    for (const auto& instance : instances) {
        const BoundingSphere actual = transformBoundingSphere(chunk, instance);
        const float required = glm::length(actual.center - bound.center) + actual.radius;
        if (required > bound.radius + 1.0e-3f) {
            std::cerr << "Chunk envelope misses an instance: need " << required
                      << ", have " << bound.radius << '\n';
            return false;
        }
        if (!containsTransformedSamples(bound, chunk, instance, "chunk envelope")) return false;
    }
    return true;
}
} // namespace

int main() {
    using namespace mgfx::math;
    const BoundingSphere unit{vec3(0.0f), 1.0f};
    std::array<mat4, 6> transforms{};
    for (auto& transform : transforms) transform = mat4(1.0f);
    // Orthogonal quarter turn, nonuniform/reflected scale, shear, near-unit,
    // and subnormal-squared coefficients exercise distinct stretch cases.
    transforms[1][0] = vec4(0, 1, 0, 0);
    transforms[1][1] = vec4(-1, 0, 0, 0);
    transforms[2][0][0] = -2.0f;
    transforms[2][1][1] = 0.5f;
    transforms[2][2][2] = 3.0f;
    transforms[3][1][0] = 1.0f;
    transforms[4][0][0] = std::nextafter(1.0f, 2.0f);
    transforms[5][0][0] = transforms[5][1][1] = transforms[5][2][2] = 1.0e-20f;
    for (const auto& transform : transforms) {
        if (!containsTransformedSamples(transformBoundingSphere(unit, transform), unit,
                                        transform, "transformed sphere")) return 1;
    }
    if (linearScaleUpperBound(transforms[4]) < transforms[4][0][0]) {
        std::cerr << "Near-unit scale was underestimated\n";
        return 1;
    }

    const std::array<std::array<BoundingSphere, 2>, 3> nearPairs{{
        {{{vec3(0.0f), 1.0f}, {vec3(0.0f), 2.0f}}},
        {{{vec3(0.0f), 1.0f}, {vec3(5.0e-7f, -2.0e-7f, 0.0f), 1.0f}}},
        {{{vec3(0.0f), 0.0f}, {vec3(1.0e-30f, -1.0e-30f, 0.0f), 0.0f}}},
    }};
    for (const auto& pair : nearPairs) {
        const BoundingSphere merged = mergeBoundingSpheres(pair[0], pair[1]);
        if (!containsSphere(merged, pair[0]) || !containsSphere(merged, pair[1])) {
            std::cerr << "Near-coincident merge does not contain both spheres\n";
            return 1;
        }
    }

    const auto planes = extractFrustumPlanes(mat4(1.0f));
    if (!sphereIntersectsFrustum({vec3(-2.0f, 0.0f, 0.5f), 1.0f}, planes)
        || !sphereIntersectsFrustum({vec3(0.0f, 0.0f, 0.5f), 0.25f}, planes)
        || sphereIntersectsFrustum({vec3(-2.01f, 0.0f, 0.5f), 1.0f}, planes)) {
        std::cerr << "Frustum tangent/inside/outside result is incorrect\n";
        return 1;
    }

    const BoundingSphere mesh{vec3(0.0f), 10.0f};
    std::array<mat4, 9> instances{};
    for (auto& instance : instances) instance = mat4(1.0f);
    instances[0][0][0] = instances[0][1][1] = instances[0][2][2] = 10.0f;
    instances[1][3].x = 1000.0f;
    // The former shrinking rule missed the distant unit-scale instance here.
    if (!containsEveryInstance(mesh, {vec3(0.0f), 1.0f}, instances)) return 1;

    // Include shifted chunks, nonuniform scales and a sheared instance: the
    // optimized path must contain the existing per-instance reference bounds.
    instances[2][0][0] = 2.0f;
    instances[2][1][0] = 2.0f;
    instances[2][2][0] = 2.0f;
    instances[2][3] = vec4(-32.0f, 15.0f, -4.0f, 1.0f);
    const std::array<BoundingSphere, 4> chunks{{
        {vec3(2.0f, -3.0f, 1.0f), 0.75f},
        {vec3(10.0f, 5.0f, -2.0f), 12.0f},
        {vec3(0.0f), 12.0f},
        mesh,
    }};
    for (const auto& chunk : chunks) {
        if (!containsEveryInstance(mesh, chunk, instances)) return 1;
    }
    return 0;
}
