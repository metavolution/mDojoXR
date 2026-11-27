#include "mgfx/procedural2B/core/PlacementValidation.h"
#include "mgfx/scene/DynamicInstance.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace mgfx::procedural2B {
namespace {

bool finiteVec(const math::vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool affine(const math::mat4& m) noexcept {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!std::isfinite(m[c][r])) return false;
    return m[0][3] == 0.0f && m[1][3] == 0.0f &&
           m[2][3] == 0.0f && m[3][3] == 1.0f;
}

bool inside(const math::vec3& v, const WalkableFloorExemption& floor) noexcept {
    return v.x >= floor.minWorld.x && v.y >= floor.minWorld.y && v.z >= floor.minWorld.z &&
           v.x <= floor.maxWorld.x && v.y <= floor.maxWorld.y && v.z <= floor.maxWorld.z;
}

struct Triangle {
    glm::dvec3 a, b, c;
    std::uint32_t depth;
};

// Prove that each fixed-size batch is a closed independent triangle surface,
// not merely a set of arbitrary open triangles split into convenient ranges.
bool closedBoxGroups(const scene::MeshData& mesh) {
    if (mesh.vertices.empty() || mesh.vertices.size() % 24u != 0 ||
        mesh.indices.size() % 36u != 0 || mesh.vertices.size() / 24u != mesh.indices.size() / 36u)
        return false;
    for (std::size_t group = 0; group < mesh.vertices.size() / 24u; ++group) {
        std::array<math::vec3, 8> corners{};
        std::array<unsigned, 8> occurrences{};
        std::array<unsigned, 24> cornerForVertex{};
        unsigned unique = 0;
        for (unsigned i = 0; i < 24; ++i) {
            const auto& p = mesh.vertices[group * 24u + i].position;
            if (!finiteVec(p)) return false;
            unsigned corner = 0;
            while (corner < unique && !(corners[corner] == p)) ++corner;
            if (corner == unique) {
                if (unique == corners.size()) return false;
                corners[unique++] = p;
            }
            ++occurrences[corner];
            cornerForVertex[i] = corner;
        }
        if (unique != 8u) return false;
        for (const auto count : occurrences) if (count != 3u) return false;
        struct Edge { unsigned lo, hi, count; };
        std::array<Edge, 36> edges{};
        unsigned edgeCount = 0;
        for (unsigned tri = 0; tri < 12; ++tri) {
            unsigned cornersInTriangle[3]{};
            for (unsigned k = 0; k < 3; ++k) {
                const auto index = mesh.indices[group * 36u + tri * 3u + k];
                const auto base = group * 24u;
                if (index < base || static_cast<std::size_t>(index) >= base + 24u) return false;
                cornersInTriangle[k] = cornerForVertex[static_cast<std::size_t>(index) - base];
            }
            if (cornersInTriangle[0] == cornersInTriangle[1] ||
                cornersInTriangle[1] == cornersInTriangle[2] ||
                cornersInTriangle[2] == cornersInTriangle[0]) return false;
            for (unsigned k = 0; k < 3; ++k) {
                const auto a = cornersInTriangle[k], b = cornersInTriangle[(k + 1u) % 3u];
                const auto lo = std::min(a, b), hi = std::max(a, b);
                unsigned edge = 0;
                while (edge < edgeCount && (edges[edge].lo != lo || edges[edge].hi != hi)) ++edge;
                if (edge == edgeCount) edges[edgeCount++] = {lo, hi, 0u};
                if (++edges[edge].count > 2u) return false;
            }
        }
        if (edgeCount != 18u) return false;
        for (unsigned i = 0; i < edgeCount; ++i) if (edges[i].count != 2u) return false;
    }
    return true;
}

struct LocalBounds { glm::dvec3 lo, hi; };
LocalBounds boundsFor(const scene::MeshData& mesh, std::size_t first, std::size_t count) {
    LocalBounds bounds{glm::dvec3(std::numeric_limits<double>::infinity()),
                       glm::dvec3(-std::numeric_limits<double>::infinity())};
    for (std::size_t i = first; i < first + count; ++i) {
        const glm::dvec3 p(mesh.vertices[i].position);
        bounds.lo = glm::min(bounds.lo, p);
        bounds.hi = glm::max(bounds.hi, p);
    }
    return bounds;
}

bool boundsMayContain(const LocalBounds& bounds, const math::mat4& transform,
                      const math::vec3& point, float displacement, float fieldError) {
    glm::dvec3 lo(std::numeric_limits<double>::infinity());
    glm::dvec3 hi(-std::numeric_limits<double>::infinity());
    glm::dvec3 roundoffMagnitude(1.0);
    const glm::dmat4 m(transform);
    for (unsigned corner = 0; corner < 8; ++corner) {
        const glm::dvec3 p{corner & 1u ? bounds.hi.x : bounds.lo.x,
                           corner & 2u ? bounds.hi.y : bounds.lo.y,
                           corner & 4u ? bounds.hi.z : bounds.lo.z};
        const glm::dvec3 q(m * glm::dvec4(p, 1.0));
        lo = glm::min(lo, q); hi = glm::max(hi, q);
        for (int axis = 0; axis < 3; ++axis) {
            // Bound intermediate products as well as the result: translation
            // and basis terms can cancel even when their float error is large.
            const double absoluteTerms = std::abs(m[0][axis] * p.x) + std::abs(m[1][axis] * p.y) +
                std::abs(m[2][axis] * p.z) + std::abs(m[3][axis]);
            roundoffMagnitude[axis] = std::max(roundoffMagnitude[axis], absoluteTerms);
        }
    }
    for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(lo[axis]) || !std::isfinite(hi[axis])) return true;
        const double magnitude = std::max({1.0, std::abs(lo[axis]), std::abs(hi[axis]), roundoffMagnitude[axis]});
        const double margin = static_cast<double>(displacement) + fieldError +
            32.0 * std::numeric_limits<float>::epsilon() * magnitude;
        if (static_cast<double>(point[axis]) < lo[axis] - margin ||
            static_cast<double>(point[axis]) > hi[axis] + margin) return false;
    }
    return true;
}

} // namespace

PlacementValidationResult validatePlacement(
    const scene::Scene& scene, const ISpatialKeepoutField& field,
    const PlacementValidationPolicy& policy) {
    PlacementValidationResult result{};
    if (!policy.fieldLipschitz || !std::isfinite(*policy.fieldLipschitz) ||
        *policy.fieldLipschitz < 0.0f || !std::isfinite(policy.fieldErrorBound) ||
        policy.fieldErrorBound < 0.0f || !std::isfinite(policy.requiredClearance) ||
        policy.requiredClearance < 0.0f || policy.maxDisplacementByObject.size() != scene.objects.size() ||
        policy.solidKindByObject.size() != scene.objects.size() ||
        policy.maxWorkItems == 0u || policy.maxWorkItems > 10000000u ||
        policy.maxSubdivisionDepth > 24u || scene.objects.size() > policy.maxWorkItems) return result;
    if (!policy.protectedPoint && !dynamic_cast<const EmptyKeepoutField*>(&field)) return result;
    if (policy.protectedPoint) {
        if (!finiteVec(*policy.protectedPoint)) return result;
        const float signedDistance = field.signedClearance(*policy.protectedPoint);
        if (!std::isfinite(signedDistance) ||
            static_cast<double>(signedDistance) + policy.fieldErrorBound >= 0.0) return result;
    }
    for (const float displacement : policy.maxDisplacementByObject) {
        if (!std::isfinite(displacement) || displacement < 0.0f || displacement > 10.0f) return result;
    }

    std::vector<bool> exempt(scene.objects.size(), false);
    if (policy.walkableFloor) {
        const auto& floor = *policy.walkableFloor;
        const float deck = field.deckElevationY();
        if (!finiteVec(floor.minWorld) || !finiteVec(floor.maxWorld) ||
            !std::isfinite(deck) || !std::isfinite(floor.deckTolerance) ||
            floor.deckTolerance < 0.0f || floor.deckTolerance > 0.05f ||
            floor.minWorld.x > floor.maxWorld.x || floor.minWorld.y > floor.maxWorld.y ||
            floor.minWorld.z > floor.maxWorld.z || floor.minWorld.y > deck ||
            floor.maxWorld.y < deck ||
            static_cast<double>(deck) - floor.minWorld.y > 0.5 ||
            floor.objectIndices.size() > policy.maxWorkItems ||
            static_cast<double>(floor.maxWorld.y) > static_cast<double>(deck) + floor.deckTolerance)
            return result;
        for (const std::size_t i : floor.objectIndices) {
            if (i >= exempt.size() || exempt[i]) return result;
            exempt[i] = true;
        }
    }

    bool anyTriangles = false;
    double lowerBound = std::numeric_limits<double>::infinity();
    const auto consumeWork = [&]() {
        if (result.workItems >= policy.maxWorkItems) return false;
        ++result.workItems;
        return true;
    };
    const auto fail = [&](PlacementStatus status, PlacementReason reason) {
        result.status = status;
        result.reason = reason;
        result.clearanceLowerBound.reset();
        return result;
    };
    std::vector<Triangle> pending;
    pending.reserve(26u);
    for (std::size_t oi = 0; oi < scene.objects.size(); ++oi) {
        result.objectIndex = oi;
        result.triangleIndex = 0u;
        if (!consumeWork()) return fail(PlacementStatus::Unknown, PlacementReason::WorkLimit);
        const auto& object = scene.objects[oi];
        if (object.hasSkinning || object.nodePose.nodeIndex != -1)
            return fail(PlacementStatus::Unknown, PlacementReason::UnsupportedAnimation);
        if (object.mesh < 0 || static_cast<std::size_t>(object.mesh) >= scene.meshes.size() || !affine(object.transform))
            return fail(PlacementStatus::Unknown, PlacementReason::InvalidGeometry);
        const auto& mesh = scene.meshes[object.mesh];
        if (mesh.indices.empty() || mesh.indices.size() % 3u != 0u)
            return fail(PlacementStatus::Unknown, PlacementReason::InvalidGeometry);
        const auto kind = policy.solidKindByObject[oi];
        if (kind != PlacementSolidKind::OpenSurface && kind != PlacementSolidKind::ConservativeBounds &&
            kind != PlacementSolidKind::BoxGroups)
            return fail(PlacementStatus::Unknown, PlacementReason::UnknownSolidTopology);
        const auto groups = kind == PlacementSolidKind::BoxGroups ? mesh.vertices.size() / 24u : 0u;
        if (kind == PlacementSolidKind::BoxGroups) {
            if (groups > policy.maxWorkItems - result.workItems)
                return fail(PlacementStatus::Unknown, PlacementReason::WorkLimit);
            result.workItems += groups;
            if (!closedBoxGroups(mesh))
                return fail(PlacementStatus::Unknown, PlacementReason::UnknownSolidTopology);
        }
        LocalBounds wholeBounds{};
        if (policy.protectedPoint && kind == PlacementSolidKind::ConservativeBounds) {
            if (mesh.vertices.empty() || mesh.vertices.size() > policy.maxWorkItems - result.workItems)
                return fail(PlacementStatus::Unknown, PlacementReason::WorkLimit);
            result.workItems += mesh.vertices.size();
            wholeBounds = boundsFor(mesh, 0, mesh.vertices.size());
        }
        const auto wind = object.metadata.find("mgfx:wind_sway");
        if (exempt[oi] && (policy.maxDisplacementByObject[oi] != 0.0f || object.windSway ||
            (wind != object.metadata.end() && (wind->second == "true" || wind->second == "1"))))
            return fail(PlacementStatus::Unknown, PlacementReason::ExemptionOutsideDomain);
        const std::size_t explicitCount = scene::explicitInstanceCount(object);
        const std::size_t instanceCount = std::max<std::size_t>(1u, explicitCount);
        for (std::size_t instance = 0; instance < instanceCount; ++instance) {
            if (!consumeWork()) return fail(PlacementStatus::Unknown, PlacementReason::WorkLimit);
            math::mat4 transform = object.transform;
            if (explicitCount != 0) {
                const auto& instanceModel = object.instanceAttributes.empty()
                    ? object.instanceTransforms[instance] : object.instanceAttributes[instance].model;
                if (!affine(instanceModel))
                    return fail(PlacementStatus::Unknown, PlacementReason::InvalidGeometry);
                transform = transform * instanceModel;
                if (!affine(transform)) return fail(PlacementStatus::Unknown, PlacementReason::InvalidGeometry);
            }
            // An explicitly exempt walkable floor is allowed to overlap the
            // protected volume. Its complete referenced surface is still
            // checked below against the narrow, host-declared floor box.
            if (!exempt[oi] && policy.protectedPoint && kind == PlacementSolidKind::ConservativeBounds &&
                boundsMayContain(wholeBounds, transform, *policy.protectedPoint,
                    policy.maxDisplacementByObject[oi], policy.fieldErrorBound))
                return fail(PlacementStatus::Unknown, PlacementReason::PossibleSolidContainment);
            if (!exempt[oi] && policy.protectedPoint && kind == PlacementSolidKind::BoxGroups) {
                for (std::size_t group = 0; group < groups; ++group) {
                    if (!consumeWork()) return fail(PlacementStatus::Unknown, PlacementReason::WorkLimit);
                    if (boundsMayContain(boundsFor(mesh, group * 24u, 24u), transform,
                        *policy.protectedPoint, policy.maxDisplacementByObject[oi], policy.fieldErrorBound))
                        return fail(PlacementStatus::Unknown, PlacementReason::PossibleSolidContainment);
                }
            }
            for (std::size_t index = 0; index < mesh.indices.size(); index += 3u) {
                result.triangleIndex = index / 3u;
                if (!consumeWork()) return fail(PlacementStatus::Unknown, PlacementReason::WorkLimit);
                math::vec3 v[3];
                for (std::size_t corner = 0; corner < 3u; ++corner) {
                    const auto vertexIndex = mesh.indices[index + corner];
                    if (vertexIndex >= mesh.vertices.size() || !finiteVec(mesh.vertices[vertexIndex].position))
                        return fail(PlacementStatus::Unknown, PlacementReason::InvalidGeometry);
                    v[corner] = math::vec3(transform * math::vec4(mesh.vertices[vertexIndex].position, 1.0f));
                    if (!finiteVec(v[corner])) return fail(PlacementStatus::Unknown, PlacementReason::InvalidGeometry);
                }
                anyTriangles = true;
                if (exempt[oi]) {
                    if (!inside(v[0], *policy.walkableFloor) || !inside(v[1], *policy.walkableFloor) ||
                        !inside(v[2], *policy.walkableFloor))
                        return fail(PlacementStatus::Unknown, PlacementReason::ExemptionOutsideDomain);
                    ++result.exemptTriangles;
                    continue;
                }
                pending.clear();
                pending.push_back({glm::dvec3(v[0]), glm::dvec3(v[1]), glm::dvec3(v[2]), 0u});
                while (!pending.empty()) {
                    if (!consumeWork()) return fail(PlacementStatus::Unknown, PlacementReason::WorkLimit);
                    const Triangle t = pending.back();
                    pending.pop_back();
                    const glm::dvec3 center = (t.a + t.b + t.c) / 3.0;
                    const math::vec3 query(center);
                    if (!finiteVec(query)) return fail(PlacementStatus::Unknown, PlacementReason::InvalidGeometry);
                    const float clearance = field.signedClearance(query);
                    if (!std::isfinite(clearance)) return fail(PlacementStatus::Unknown, PlacementReason::InvalidField);
                    const glm::dvec3 q(query);
                    double radius = std::max({glm::length(t.a - q), glm::length(t.b - q), glm::length(t.c - q)});
                    // Inflate the double calculation to account for finite arithmetic;
                    // the separate field error bound is the caller's responsibility.
                    radius += 32.0 * std::numeric_limits<double>::epsilon() *
                              std::max({1.0, glm::length(t.a), glm::length(t.b), glm::length(t.c), radius});
                    const double threshold = static_cast<double>(policy.requiredClearance) +
                                             policy.maxDisplacementByObject[oi];
                    const double lower = static_cast<double>(clearance) - policy.fieldErrorBound -
                                         static_cast<double>(*policy.fieldLipschitz) * radius;
                    if (lower >= threshold) {
                        lowerBound = std::min(lowerBound, lower - policy.maxDisplacementByObject[oi]);
                        continue;
                    }
                    // The float query may lie just off the double-precision
                    // triangle. Account for that displacement before declaring
                    // a point on the triangle to violate the policy.
                    const double queryOffset = glm::length(center - q) +
                        32.0 * std::numeric_limits<double>::epsilon() *
                        std::max({1.0, glm::length(t.a), glm::length(t.b), glm::length(t.c)});
                    if (static_cast<double>(clearance) + policy.fieldErrorBound +
                        static_cast<double>(*policy.fieldLipschitz) * queryOffset < threshold)
                        return fail(PlacementStatus::Violation, PlacementReason::ClearanceViolation);
                    if (t.depth >= policy.maxSubdivisionDepth)
                        return fail(PlacementStatus::Unknown, PlacementReason::SubdivisionLimit);
                    // Bisect the longest edge. Children cover the original triangle;
                    // their bounding spheres become progressively tighter.
                    const double ab = glm::length(t.b - t.a);
                    const double bc = glm::length(t.c - t.b);
                    const double ca = glm::length(t.a - t.c);
                    if (ab >= bc && ab >= ca) {
                        const auto m = (t.a + t.b) * 0.5;
                        pending.push_back({t.a, m, t.c, t.depth + 1u});
                        pending.push_back({m, t.b, t.c, t.depth + 1u});
                    } else if (bc >= ca) {
                        const auto m = (t.b + t.c) * 0.5;
                        pending.push_back({t.a, t.b, m, t.depth + 1u});
                        pending.push_back({t.a, m, t.c, t.depth + 1u});
                    } else {
                        const auto m = (t.c + t.a) * 0.5;
                        pending.push_back({t.a, t.b, m, t.depth + 1u});
                        pending.push_back({m, t.b, t.c, t.depth + 1u});
                    }
                }
            }
        }
    }
    if (!anyTriangles) return fail(PlacementStatus::Unknown, PlacementReason::NoGeometry);
    result.status = PlacementStatus::Clear;
    result.reason = PlacementReason::None;
    if (std::isfinite(lowerBound)) result.clearanceLowerBound = lowerBound;
    return result;
}

} // namespace mgfx::procedural2B
