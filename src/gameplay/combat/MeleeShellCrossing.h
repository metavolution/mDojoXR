#pragma once

// C1b: pure, bounded BODY-LOCAL closed-shell point/face analysis.
// All input positions are derived from canonical accepted grip and actor poses.
// A segment between two source endpoints is a declared LINEAR MODEL, never
// proof of the unobserved continuous XR/rigid-body path between those samples.
// No collision/scoring/fragment authority and no allocation or frame resources.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "gameplay/combat/MeleeSolidGeometry.h"

namespace mdojo {

struct MeleeShellCrossingPolicy {
    static constexpr double kBoundaryBandM = 0.0005;       // 0.5 mm
    static constexpr double kInteriorWitnessMarginM = 0.003; // 3 mm
    static constexpr double kFaceEdgeClearanceM = 0.002;   // avoid edge/vertex face ambiguity
    static constexpr double kMinimumThroughSpanM = 0.04;  // reject shallow sliver chords
    static constexpr double kMinimumInteriorDepthM = 0.006;
    static constexpr double kMaxThroughFaceNormalDot = 0.7;
};

enum class MeleeShellPointRegion : std::uint8_t {
    Invalid, Outside, Boundary, Inside
};

struct MeleeShellPointClassification {
    MeleeShellPointRegion region = MeleeShellPointRegion::Invalid;
    double maxOutwardDistanceM = 0.0;
};

[[nodiscard]] inline glm::dvec3 meleeShellFaceNormal(std::size_t face) noexcept {
    if (face >= kMeleeShellSolid.faces.size()) return glm::dvec3(0.0);
    const auto& triangle = kMeleeShellSolid.faces[face];
    const auto& a = kMeleeShellSolid.vertices[triangle[0]];
    const auto n = glm::cross(kMeleeShellSolid.vertices[triangle[1]] - a,
                              kMeleeShellSolid.vertices[triangle[2]] - a);
    const double length = glm::length(n);
    if (!std::isfinite(length) || length <= 1.0e-14) return glm::dvec3(0.0);
    return n / length;
}

// Strict inside classification applies to the SAME fixed blade material point
// across time. A shell section somewhere else on the blade cannot satisfy it.
[[nodiscard]] inline MeleeShellPointClassification classifyMeleeShellPoint(
    const glm::dvec3& point) noexcept {
    MeleeShellPointClassification out;
    if (!finiteMeleeVector(point) || glm::length(point) > 10000.0) return out;
    double maxDistance = -std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < kMeleeShellSolid.faces.size(); ++i) {
        const auto n = meleeShellFaceNormal(i);
        if (glm::dot(n, n) < 0.5) return {};
        const double distance = glm::dot(n,
            point - kMeleeShellSolid.vertices[kMeleeShellSolid.faces[i][0]]);
        if (!std::isfinite(distance)) return {};
        maxDistance = std::max(maxDistance, distance);
    }
    out.maxOutwardDistanceM = maxDistance;
    out.region = maxDistance > MeleeShellCrossingPolicy::kBoundaryBandM
        ? MeleeShellPointRegion::Outside
        : maxDistance < -MeleeShellCrossingPolicy::kInteriorWitnessMarginM
            ? MeleeShellPointRegion::Inside : MeleeShellPointRegion::Boundary;
    return out;
}

enum class MeleeShellPathDirection : std::uint8_t { Enter, Exit };
enum class MeleeShellFaceStatus : std::uint8_t {
    Invalid, NotCrossing, EdgeAmbiguous, FaceWitness
};

struct MeleeShellFaceWitness {
    MeleeShellFaceStatus status = MeleeShellFaceStatus::Invalid;
    std::uint8_t face = 0xff;
    double fraction = 0.0; // on the MODEL chord between two accepted endpoints
    glm::dvec3 pointLocal{0.0};
};

// Convex clipping of the linear point-to-point chord. The two endpoints MUST
// have definite Outside/Inside classifications in the requested order.
// Reject grazing face edges and competing face planes; never guess a side.
[[nodiscard]] inline MeleeShellFaceWitness queryMeleeShellModeledFace(
    const glm::dvec3& from, const glm::dvec3& to,
    MeleeShellPathDirection direction) noexcept {
    MeleeShellFaceWitness out;
    const auto start = classifyMeleeShellPoint(from);
    const auto finish = classifyMeleeShellPoint(to);
    if (start.region == MeleeShellPointRegion::Invalid ||
        finish.region == MeleeShellPointRegion::Invalid) return out;
    const bool entering = direction == MeleeShellPathDirection::Enter;
    if (start.region != (entering ? MeleeShellPointRegion::Outside : MeleeShellPointRegion::Inside) ||
        finish.region != (entering ? MeleeShellPointRegion::Inside : MeleeShellPointRegion::Outside)) {
        out.status = MeleeShellFaceStatus::NotCrossing;
        return out;
    }
    const auto delta = to - from;
    double enter = 0.0, exit = 1.0;
    std::uint8_t entryFace = 0xff, exitFace = 0xff;
    for (std::size_t i = 0; i < kMeleeShellSolid.faces.size(); ++i) {
        const auto n = meleeShellFaceNormal(i);
        if (glm::dot(n, n) < 0.5) return {};
        const auto& a = kMeleeShellSolid.vertices[kMeleeShellSolid.faces[i][0]];
        const double distance = glm::dot(n, from - a);
        const double slope = glm::dot(n, delta);
        if (!std::isfinite(distance) || !std::isfinite(slope)) return {};
        if (std::abs(slope) <= 1.0e-14) {
            if (distance > 0.0) {
                out.status = MeleeShellFaceStatus::NotCrossing;
                return out;
            }
        } else {
            const double crossing = -distance / slope;
            if (!std::isfinite(crossing)) return {};
            if (slope < 0.0 && crossing > enter) {
                enter = crossing;
                entryFace = static_cast<std::uint8_t>(i);
            } else if (slope > 0.0 && crossing < exit) {
                exit = crossing;
                exitFace = static_cast<std::uint8_t>(i);
            }
        }
    }
    if (enter > exit || enter < 0.0 || exit > 1.0) {
        out.status = MeleeShellFaceStatus::NotCrossing;
        return out;
    }
    const auto face = entering ? entryFace : exitFace;
    const double fraction = entering ? enter : exit;
    if (face == 0xff || fraction <= 0.0 || fraction >= 1.0) {
        out.status = MeleeShellFaceStatus::EdgeAmbiguous;
        return out;
    }
    out.pointLocal = from + fraction * delta;
    out.fraction = fraction;
    // The witness must be on ONE stable face, not near an edge, corner, or a
    // numerically competing plane. These are conservative *content* margins.
    for (std::size_t i = 0; i < kMeleeShellSolid.faces.size(); ++i) {
        const auto n = meleeShellFaceNormal(i);
        if (glm::dot(n, n) < 0.5) return {};
        const double signedM = glm::dot(n,
            out.pointLocal - kMeleeShellSolid.vertices[kMeleeShellSolid.faces[i][0]]);
        if (!std::isfinite(signedM)) return {};
        if (i == face) {
            if (std::abs(signedM) > 1.0e-7) {
                out.status = MeleeShellFaceStatus::EdgeAmbiguous;
                return out;
            }
        } else if (signedM > -MeleeShellCrossingPolicy::kFaceEdgeClearanceM) {
            out.status = MeleeShellFaceStatus::EdgeAmbiguous;
            return out;
        }
    }
    out.status = MeleeShellFaceStatus::FaceWitness;
    out.face = face;
    return out;
}

enum class MeleeShellExitTopology : std::uint8_t {
    Unresolved, SameFaceWithdrawal, DifferentFaceShallowOrAmbiguous,
    ThroughShellChordModel
};

// Does NOT classify physical severance. These are faces crossed by a LINEAR
// interpolation between accepted source endpoints and the known shell model.
[[nodiscard]] inline MeleeShellExitTopology classifyMeleeShellExitTopology(
    const MeleeShellFaceWitness& entry, const MeleeShellFaceWitness& exit,
    double observedEndpointInteriorDepthM) noexcept {
    if (entry.status != MeleeShellFaceStatus::FaceWitness ||
        exit.status != MeleeShellFaceStatus::FaceWitness ||
        !std::isfinite(observedEndpointInteriorDepthM))
        return MeleeShellExitTopology::Unresolved;
    if (entry.face == exit.face) return MeleeShellExitTopology::SameFaceWithdrawal;
    const auto n1 = meleeShellFaceNormal(entry.face);
    const auto n2 = meleeShellFaceNormal(exit.face);
    const double alignment = glm::dot(n1, n2);
    if (!std::isfinite(alignment)) return MeleeShellExitTopology::Unresolved;
    if (observedEndpointInteriorDepthM < MeleeShellCrossingPolicy::kMinimumInteriorDepthM ||
        glm::length(entry.pointLocal - exit.pointLocal) <
            MeleeShellCrossingPolicy::kMinimumThroughSpanM ||
        alignment > MeleeShellCrossingPolicy::kMaxThroughFaceNormalDot)
        return MeleeShellExitTopology::DifferentFaceShallowOrAmbiguous;
    return MeleeShellExitTopology::ThroughShellChordModel;
}

} // namespace mdojo
