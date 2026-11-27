#pragma once

// D1a: conservative, CPU-only complementary clipping of the immutable closed
// buzzsaw shell, using ONE shared body-local plane and ONE shared set of cut
// vertices. This is a mesh PREVIEW/authoring product, not a physical severance
// decision, actor death, fragment simulation or live renderer submission.
//
// Reject source-vertex grazing, tiny halves, non-manifold output and volume
// mismatch. No heap, GPU, IO, random state or unbounded iteration.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <tuple>

#include "gameplay/combat/MeleeCutAssessment.h"

namespace mdojo {

struct MeleeShellSplitPolicy {
    static constexpr std::size_t kMaxOriginalVertices =
        std::tuple_size_v<decltype(kMeleeShellSolid.vertices)>;
    static constexpr std::size_t kMaxEdgeCuts =
        3 * std::tuple_size_v<decltype(kMeleeShellSolid.faces)> / 2;
    static constexpr std::size_t kMaxVertices = kMaxOriginalVertices + kMaxEdgeCuts;
    static constexpr std::size_t kMaxFaces = 128;
    static constexpr double kSourceVertexPlaneMarginM = 0.00005;
    static constexpr double kMinimumCutAreaM2 = 0.0001;
    static constexpr double kMinimumHalfVolumeFraction = 0.05;
    static constexpr double kMinimumTriangleAreaM2 = 1.0e-10;
    static_assert(kMaxVertices < 0xff);
};

struct MeleeShellHalfMesh {
    std::array<glm::dvec3, MeleeShellSplitPolicy::kMaxVertices> vertices{};
    std::array<MeleeSolidFace, MeleeShellSplitPolicy::kMaxFaces> faces{};
    std::uint8_t vertexCount = 0;
    std::uint16_t faceCount = 0;
    double signedVolumeM3 = 0.0;
};

enum class MeleeShellSplitStatus : std::uint8_t {
    Ineligible, InvalidPlane, GrazingSourceVertex, DegenerateContour,
    CapacityExceeded, OpenOrDegenerateHalf, VolumeMismatch, ClosedPreviewPair
};

struct MeleeShellSplitPreview {
    MeleeShellSplitStatus status = MeleeShellSplitStatus::Ineligible;
    MeleeShellHalfMesh positive{}, negative{};
    double sharedCapAreaM2 = 0.0;
    double sourceVolumeM3 = 0.0;
    std::uint8_t sharedCutVertices = 0;
    // Populated only on complete admission; binds this geometry to the
    // EXACT actor/attack/plane assessment that produced its cut contour.
    std::uint64_t sourceActorLifetime = 0, sourceAttackId = 0;
    glm::dvec3 sourcePlanePointLocal{0.0};
    glm::dvec3 sourcePlaneNormalLocal{0.0};

    [[nodiscard]] bool complete() const noexcept {
        return status == MeleeShellSplitStatus::ClosedPreviewPair;
    }
};

namespace melee_shell_split_detail {

constexpr std::uint8_t kMissing = 0xff;
struct VertexRef {
    bool edge = false;
    std::uint8_t index = kMissing;
};

struct Builder {
    MeleeShellHalfMesh mesh{};
    std::array<std::uint8_t, MeleeShellSplitPolicy::kMaxOriginalVertices> originalMap{};
    std::array<std::uint8_t, MeleeShellSplitPolicy::kMaxEdgeCuts> cutMap{};
    const std::array<glm::dvec3, MeleeShellSplitPolicy::kMaxEdgeCuts>* cutPoints = nullptr;

    explicit Builder(const std::array<glm::dvec3, MeleeShellSplitPolicy::kMaxEdgeCuts>& points)
        : cutPoints(&points) {
        originalMap.fill(kMissing);
        cutMap.fill(kMissing);
    }

    [[nodiscard]] std::uint8_t vertex(VertexRef ref) noexcept {
        if (ref.index == kMissing) return kMissing;
        if ((ref.edge && ref.index >= cutMap.size()) ||
            (!ref.edge && ref.index >= originalMap.size())) return kMissing;
        auto& slot = ref.edge ? cutMap[ref.index] : originalMap[ref.index];
        if (slot != kMissing) return slot;
        if (mesh.vertexCount >= mesh.vertices.size()) return kMissing;
        slot = mesh.vertexCount++;
        mesh.vertices[slot] = ref.edge ? (*cutPoints)[ref.index] :
            kMeleeShellSolid.vertices[ref.index];
        return slot;
    }

    [[nodiscard]] bool triangle(VertexRef a, VertexRef b, VertexRef c) noexcept {
        const auto ia = vertex(a), ib = vertex(b), ic = vertex(c);
        if (ia == kMissing || ib == kMissing || ic == kMissing ||
            ia == ib || ib == ic || ia == ic || mesh.faceCount >= mesh.faces.size()) return false;
        const auto& p = mesh.vertices[ia];
        const auto& q = mesh.vertices[ib];
        const auto& r = mesh.vertices[ic];
        const double twiceArea = glm::length(glm::cross(q - p, r - p));
        if (!std::isfinite(twiceArea) ||
            twiceArea <= 2.0 * MeleeShellSplitPolicy::kMinimumTriangleAreaM2) return false;
        mesh.faces[mesh.faceCount++] = {ia, ib, ic};
        return true;
    }
};

struct DirectedEdge {
    std::uint8_t low = 0, high = 0;
    std::int8_t sign = 0;
};

// An oriented, watertight triangle manifold has precisely one forward and
// one backward halfedge for each undirected edge.
[[nodiscard]] inline bool closedOriented(const MeleeShellHalfMesh& mesh) noexcept {
    if (mesh.faceCount < 4 || mesh.faceCount > mesh.faces.size() ||
        mesh.vertexCount < 4 || mesh.vertexCount > mesh.vertices.size()) return false;
    std::array<DirectedEdge, 3 * MeleeShellSplitPolicy::kMaxFaces> edges{};
    std::size_t n = 0;
    for (std::size_t i = 0; i < mesh.faceCount; ++i) {
        const auto face = mesh.faces[i];
        for (std::size_t j = 0; j < 3; ++j) {
            const auto a = face[j], b = face[(j + 1) % 3];
            if (a == b || a >= mesh.vertexCount || b >= mesh.vertexCount) return false;
            edges[n++] = {std::min(a, b), std::max(a, b),
                          static_cast<std::int8_t>(a < b ? 1 : -1)};
        }
    }
    std::sort(edges.begin(), edges.begin() + n, [](const auto& a, const auto& b) {
        return a.low == b.low ? a.high < b.high : a.low < b.low;
    });
    for (std::size_t i = 0; i < n;) {
        if (i + 1 >= n || edges[i].low != edges[i + 1].low ||
            edges[i].high != edges[i + 1].high ||
            edges[i].sign + edges[i + 1].sign != 0) return false;
        if (i + 2 < n && edges[i].low == edges[i + 2].low &&
            edges[i].high == edges[i + 2].high) return false;
        i += 2;
    }
    return true;
}

[[nodiscard]] inline double signedVolume(const MeleeShellHalfMesh& mesh) noexcept {
    double sixTimes = 0.0;
    for (std::size_t i = 0; i < mesh.faceCount; ++i) {
        const auto f = mesh.faces[i];
        sixTimes += glm::dot(mesh.vertices[f[0]],
            glm::cross(mesh.vertices[f[1]], mesh.vertices[f[2]]));
    }
    return sixTimes / 6.0;
}

[[nodiscard]] inline double originalSignedVolume() noexcept {
    double sixTimes = 0.0;
    for (const auto& f : kMeleeShellSolid.faces)
        sixTimes += glm::dot(kMeleeShellSolid.vertices[f[0]],
            glm::cross(kMeleeShellSolid.vertices[f[1]], kMeleeShellSolid.vertices[f[2]]));
    return sixTimes / 6.0;
}

} // namespace melee_shell_split_detail

// Only an explicit *bounded model* assessment can request this preview. Even
// ClosedPreviewPair never grants permission to score a kill or remove the actor.
[[nodiscard]] inline MeleeShellSplitPreview prepareMeleeShellSplitPreview(
    const MeleeCutAssessment& assessment) noexcept {
    using namespace melee_shell_split_detail;
    MeleeShellSplitPreview out;
    if (!assessment.boundedModeledPreviewEligible()) return out;
    out.status = MeleeShellSplitStatus::InvalidPlane;
    const glm::dvec3 origin = assessment.plane.pointLocal;
    glm::dvec3 normal = assessment.plane.normalLocal;
    if (!finiteMeleeVector(origin) || !finiteMeleeVector(normal)) return out;
    const double norm = glm::length(normal);
    if (!std::isfinite(norm) || norm < 1.0e-12) return out;
    normal /= norm;
    if (glm::length(origin) > 10000.0) return out;

    std::array<double, MeleeShellSplitPolicy::kMaxOriginalVertices> distance{};
    for (std::size_t i = 0; i < distance.size(); ++i) {
        distance[i] = glm::dot(normal, kMeleeShellSolid.vertices[i] - origin);
        if (!std::isfinite(distance[i])) return out;
        if (std::abs(distance[i]) <= MeleeShellSplitPolicy::kSourceVertexPlaneMarginM) {
            out.status = MeleeShellSplitStatus::GrazingSourceVertex;
            return out;
        }
    }
    std::array<std::array<std::int16_t, MeleeShellSplitPolicy::kMaxOriginalVertices>,
               MeleeShellSplitPolicy::kMaxOriginalVertices> edgeCut{};
    for (auto& row : edgeCut) row.fill(-1);
    std::array<glm::dvec3, MeleeShellSplitPolicy::kMaxEdgeCuts> cutPoints{};
    std::uint8_t cutCount = 0;
    for (const auto& face : kMeleeShellSolid.faces) {
        for (std::size_t j = 0; j < 3; ++j) {
            const std::uint8_t a = face[j], b = face[(j + 1) % 3];
            if ((distance[a] > 0.0) == (distance[b] > 0.0) || edgeCut[a][b] >= 0) continue;
            if (cutCount >= cutPoints.size()) {
                out.status = MeleeShellSplitStatus::CapacityExceeded;
                return out;
            }
            const double t = distance[a] / (distance[a] - distance[b]);
            const auto p = glm::mix(kMeleeShellSolid.vertices[a],
                                     kMeleeShellSolid.vertices[b], t);
            if (!std::isfinite(t) || t <= 0.0 || t >= 1.0 || !finiteMeleeVector(p)) return out;
            edgeCut[a][b] = edgeCut[b][a] = static_cast<std::int16_t>(cutCount);
            cutPoints[cutCount++] = p;
        }
    }
    out.status = MeleeShellSplitStatus::DegenerateContour;
    if (cutCount < 3) return out;
    glm::dvec3 center{0.0};
    for (std::size_t i = 0; i < cutCount; ++i) center += cutPoints[i];
    center /= double(cutCount);
    const auto reference = std::abs(normal.z) < 0.9
        ? glm::dvec3(0.0, 0.0, 1.0) : glm::dvec3(0.0, 1.0, 0.0);
    const auto u = glm::normalize(glm::cross(reference, normal));
    const auto v = glm::cross(normal, u);
    std::array<std::uint8_t, MeleeShellSplitPolicy::kMaxEdgeCuts> order{};
    for (std::size_t i = 0; i < cutCount; ++i) order[i] = static_cast<std::uint8_t>(i);
    std::sort(order.begin(), order.begin() + cutCount, [&](auto a, auto b) {
        const auto da = cutPoints[a] - center, db = cutPoints[b] - center;
        const double aa = std::atan2(glm::dot(da, v), glm::dot(da, u));
        const double bb = std::atan2(glm::dot(db, v), glm::dot(db, u));
        return aa < bb;
    });
    double twiceCapArea = 0.0;
    for (std::size_t i = 0; i < cutCount; ++i) {
        const auto a = cutPoints[order[i]] - center;
        const auto b = cutPoints[order[(i + 1) % cutCount]] - center;
        const double edgeLength = glm::length(cutPoints[order[i]] -
            cutPoints[order[(i + 1) % cutCount]]);
        if (!std::isfinite(edgeLength) || edgeLength < 1.0e-7) return out;
        twiceCapArea += glm::dot(normal, glm::cross(a, b));
    }
    out.sharedCapAreaM2 = 0.5 * twiceCapArea;
    if (!std::isfinite(out.sharedCapAreaM2) ||
        out.sharedCapAreaM2 < MeleeShellSplitPolicy::kMinimumCutAreaM2) return out;

    Builder plus(cutPoints), minus(cutPoints);
    // Each original triangle can clip into a triangle or quadrilateral on
    // either side. Both sides share the exact same edge-intersection positions.
    for (const auto& face : kMeleeShellSolid.faces) {
        for (int side = 0; side < 2; ++side) {
            Builder& target = side == 0 ? plus : minus;
            std::array<VertexRef, 6> polygon{};
            std::size_t count = 0;
            for (std::size_t j = 0; j < 3; ++j) {
                const auto a = face[j], b = face[(j + 1) % 3];
                const bool insideA = side == 0 ? distance[a] > 0.0 : distance[a] < 0.0;
                const bool insideB = side == 0 ? distance[b] > 0.0 : distance[b] < 0.0;
                if (insideA) polygon[count++] = {false, a};
                if (insideA != insideB) {
                    if (edgeCut[a][b] < 0 || count >= polygon.size()) {
                        out.status = MeleeShellSplitStatus::OpenOrDegenerateHalf;
                        return out;
                    }
                    polygon[count++] = {true, static_cast<std::uint8_t>(edgeCut[a][b])};
                }
            }
            if (count >= 3)
                for (std::size_t j = 1; j + 1 < count; ++j)
                    if (!target.triangle(polygon[0], polygon[j], polygon[j + 1])) {
                        out.status = MeleeShellSplitStatus::CapacityExceeded;
                        return out;
                    }
        }
    }
    // CCW contour faces +normal: the negative half cap faces +normal, the
    // positive half cap faces -normal. The two cap surfaces are complementary.
    for (std::size_t i = 1; i + 1 < cutCount; ++i) {
        const VertexRef a{true, order[0]}, b{true, order[i]}, c{true, order[i+1]};
        if (!minus.triangle(a, b, c) || !plus.triangle(a, c, b)) {
            out.status = MeleeShellSplitStatus::CapacityExceeded;
            return out;
        }
    }
    out.status = MeleeShellSplitStatus::OpenOrDegenerateHalf;
    if (!closedOriented(plus.mesh) || !closedOriented(minus.mesh)) return out;
    const double original = originalSignedVolume();
    plus.mesh.signedVolumeM3 = signedVolume(plus.mesh);
    minus.mesh.signedVolumeM3 = signedVolume(minus.mesh);
    out.sourceVolumeM3 = std::abs(original);
    out.status = MeleeShellSplitStatus::VolumeMismatch;
    if (!std::isfinite(original) || std::abs(original) < 1.0e-8 ||
        !std::isfinite(plus.mesh.signedVolumeM3) ||
        !std::isfinite(minus.mesh.signedVolumeM3) ||
        original * plus.mesh.signedVolumeM3 <= 0.0 ||
        original * minus.mesh.signedVolumeM3 <= 0.0 ||
        std::abs(plus.mesh.signedVolumeM3) <
            out.sourceVolumeM3 * MeleeShellSplitPolicy::kMinimumHalfVolumeFraction ||
        std::abs(minus.mesh.signedVolumeM3) <
            out.sourceVolumeM3 * MeleeShellSplitPolicy::kMinimumHalfVolumeFraction ||
        std::abs((plus.mesh.signedVolumeM3 + minus.mesh.signedVolumeM3) - original) >
            std::max(1.0e-8, std::abs(original) * 2.0e-6)) return out;
    out.positive = plus.mesh;
    out.negative = minus.mesh;
    out.sharedCutVertices = cutCount;
    out.sourceActorLifetime = assessment.actorLifetime;
    out.sourceAttackId = assessment.attackId;
    out.sourcePlanePointLocal = origin;
    out.sourcePlaneNormalLocal = normal;
    out.status = MeleeShellSplitStatus::ClosedPreviewPair;
    return out;
}

} // namespace mdojo
