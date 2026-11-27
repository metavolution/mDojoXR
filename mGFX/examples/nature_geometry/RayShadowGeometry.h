#pragma once

#include <cmath>
#include <array>
#include <cstdint>
#include <span>

namespace nature_ray_lab {

struct Position { float x, y, z; };
static_assert(sizeof(Position) == 3 * sizeof(float));
enum class GeometryRejection {
    None, MissingIdentity, Empty, OverBudget, NotTriangles, NonFinitePosition,
    IndexOutOfRange, UnsupportedContent,
};
enum class ReferenceVisibility { Lit, Shadow, AmbiguousEdge };
struct GeometryPolicy {
    std::uint32_t maxVertices = 262144;
    std::uint32_t maxTriangles = 524288;
};
struct GeometryFacts {
    std::uint64_t revision = 0;
    bool opaque = false;
    bool staticGeometry = false;
    bool identityTransform = false;
};

// The same input positions and indices must be supplied to raster and AS
// uploads. A revision is host identity, not a content hash or proof of equality.
[[nodiscard]] inline GeometryRejection validateGeometry(
        std::span<const Position> positions, std::span<const std::uint32_t> indices,
        GeometryFacts facts, GeometryPolicy limits = {}) noexcept {
    if (!facts.revision) return GeometryRejection::MissingIdentity;
    if (!facts.opaque || !facts.staticGeometry || !facts.identityTransform)
        return GeometryRejection::UnsupportedContent;
    if (positions.empty() || indices.empty()) return GeometryRejection::Empty;
    if (indices.size() % 3 != 0) return GeometryRejection::NotTriangles;
    if (positions.size() > limits.maxVertices || indices.size() / 3 > limits.maxTriangles)
        return GeometryRejection::OverBudget;
    for (auto p : positions)
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            return GeometryRejection::NonFinitePosition;
    for (auto i : indices)
        if (i >= positions.size()) return GeometryRejection::IndexOutOfRange;
    return GeometryRejection::None;
}

// Independent double-precision, two-sided Möller–Trumbore oracle. Rays near
// triangle edges are unqualified: CPU/GPU intersection rules may differ there.
[[nodiscard]] inline ReferenceVisibility referenceVisibility(
        std::span<const Position> positions, std::span<const std::uint32_t> indices,
        Position origin, Position direction, double tMin, double tMax) noexcept {
    const auto sub = [](Position a, Position b) {
        return std::array<double, 3>{double(a.x)-b.x, double(a.y)-b.y, double(a.z)-b.z};
    };
    const auto cross = [](auto a, auto b) {
        return std::array<double, 3>{a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]};
    };
    const auto dot = [](auto a, auto b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; };
    const std::array<double, 3> ray{direction.x, direction.y, direction.z};
    bool edge = false;
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        if (indices[i] >= positions.size() || indices[i+1] >= positions.size() || indices[i+2] >= positions.size())
            return ReferenceVisibility::AmbiguousEdge;
        const auto a = positions[indices[i]], b = positions[indices[i+1]], c = positions[indices[i+2]];
        const auto e1 = sub(b, a), e2 = sub(c, a), h = cross(ray, e2);
        const double determinant = dot(e1, h);
        if (std::abs(determinant) < 1e-12) continue;
        const auto s = sub(origin, a);
        const double u = dot(s, h) / determinant;
        const auto q = cross(s, e1);
        const double v = dot(ray, q) / determinant;
        const double t = dot(e2, q) / determinant;
        if (t < tMin || t > tMax || u < -1e-6 || v < -1e-6 || u+v > 1.0+1e-6) continue;
        if (u < 1e-5 || v < 1e-5 || 1.0-u-v < 1e-5 ||
            t-tMin < 1e-5 || tMax-t < 1e-5) { edge = true; continue; }
        return ReferenceVisibility::Shadow;
    }
    return edge ? ReferenceVisibility::AmbiguousEdge : ReferenceVisibility::Lit;
}

} // namespace nature_ray_lab
