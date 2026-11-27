#include "../examples/nature_geometry/RayShadowGeometry.h"

#include <array>
#include <limits>

int main() {
    using namespace nature_ray_lab;
    std::array<Position, 3> vertices{{{0, 0, 0}, {1, 0, 0}, {0, 0, 1}}};
    std::array<std::uint32_t, 3> indices{0, 1, 2};
    const GeometryFacts facts{7, true, true, true};
    if (validateGeometry(vertices, indices, facts) != GeometryRejection::None) return 1;
    if (referenceVisibility(vertices, indices, {0.2f, -1, 0.2f}, {0, 1, 0}, .001, 10) != ReferenceVisibility::Shadow) return 11;
    if (referenceVisibility(vertices, indices, {2, -1, 2}, {0, 1, 0}, .001, 10) != ReferenceVisibility::Lit) return 12;
    if (referenceVisibility(vertices, indices, {0, -1, 0}, {0, 1, 0}, .001, 10) != ReferenceVisibility::AmbiguousEdge) return 13;
    if (validateGeometry(vertices, indices, {0, true, true, true}) != GeometryRejection::MissingIdentity) return 2;
    if (validateGeometry(vertices, indices, {7, false, true, true}) != GeometryRejection::UnsupportedContent) return 3;
    if (validateGeometry(vertices, indices, {7, true, false, true}) != GeometryRejection::UnsupportedContent) return 4;
    if (validateGeometry(vertices, indices, {7, true, true, false}) != GeometryRejection::UnsupportedContent) return 5;
    if (validateGeometry({}, indices, facts) != GeometryRejection::Empty) return 6;
    if (validateGeometry(vertices, std::span(indices).first(2), facts) != GeometryRejection::NotTriangles) return 7;
    if (validateGeometry(vertices, indices, facts, {2, 1}) != GeometryRejection::OverBudget) return 8;
    vertices[2].x = std::numeric_limits<float>::quiet_NaN();
    if (validateGeometry(vertices, indices, facts) != GeometryRejection::NonFinitePosition) return 9;
    vertices[2].x = 0;
    indices[2] = 3;
    if (validateGeometry(vertices, indices, facts) != GeometryRejection::IndexOutOfRange) return 10;
}
