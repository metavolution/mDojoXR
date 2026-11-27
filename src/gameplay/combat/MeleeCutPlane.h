#pragma once

// C2a: conservative BODY-LOCAL plane hypothesis, never a physical cut verdict.
// It is only available after C1b has classified distinct-face crossing chords
// between admitted source endpoints. The actual path between samples remains
// unknown: the plane is a geometric MODEL suitable for subsequent review, not
// grounds for destroying an actor or allocating complementary fragments.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "gameplay/combat/MeleeShellCrossing.h"

namespace mdojo {

struct MeleeCutPlanePolicy {
    static constexpr double kMinimumSweepSine = 0.20;
    static constexpr double kMinimumBladeAlignment = 0.8660254037844386; // 30 degrees
};

enum class MeleeCutPlaneStatus : std::uint8_t {
    Unavailable, DegenerateStroke, ModelCandidate
};

struct MeleeCutPlaneProposal {
    MeleeCutPlaneStatus status = MeleeCutPlaneStatus::Unavailable;
    glm::dvec3 pointLocal{0.0}, normalLocal{0.0};
    glm::dvec3 sweepDirectionLocal{0.0}, bladeDirectionLocal{0.0};
    double modeledTravelM = 0.0, crossingSine = 0.0;
};

[[nodiscard]] inline MeleeCutPlaneProposal proposeMeleeCutPlane(
    const MeleeShellFaceWitness& entry, const MeleeShellFaceWitness& exit,
    const glm::dvec3& interiorBladeDirection,
    const glm::dvec3& exitBladeDirection,
    const glm::dvec3& admittedInteriorPoint) noexcept {
    MeleeCutPlaneProposal out;
    if (entry.status != MeleeShellFaceStatus::FaceWitness ||
        exit.status != MeleeShellFaceStatus::FaceWitness ||
        !finiteMeleeVector(interiorBladeDirection) ||
        !finiteMeleeVector(exitBladeDirection) ||
        !finiteMeleeVector(admittedInteriorPoint) ||
        !finiteMeleeVector(entry.pointLocal) || !finiteMeleeVector(exit.pointLocal)) return out;
    out.status = MeleeCutPlaneStatus::DegenerateStroke;
    const auto travel = exit.pointLocal - entry.pointLocal;
    const double length = glm::length(travel);
    const double bladeLength = glm::length(interiorBladeDirection);
    const double exitLength = glm::length(exitBladeDirection);
    if (!std::isfinite(length) || !std::isfinite(bladeLength) ||
        !std::isfinite(exitLength) ||
        length < MeleeShellCrossingPolicy::kMinimumThroughSpanM ||
        bladeLength <= 1.0e-12 || exitLength <= 1.0e-12) return out;
    out.sweepDirectionLocal = travel / length;
    out.bladeDirectionLocal = interiorBladeDirection / bladeLength;
    out.modeledTravelM = length;
    const auto exitAxis = exitBladeDirection / exitLength;
    if (glm::dot(out.bladeDirectionLocal, exitAxis) <
        MeleeCutPlanePolicy::kMinimumBladeAlignment) return out;
    const auto cross = glm::cross(out.bladeDirectionLocal, out.sweepDirectionLocal);
    out.crossingSine = glm::length(cross);
    if (!std::isfinite(out.crossingSine) ||
        out.crossingSine < MeleeCutPlanePolicy::kMinimumSweepSine) return out;
    // Anchor to an admitted interior material point, never a rendered fragment
    // or a randomized shell center. Sign follows emitter->tip x stroke travel.
    out.pointLocal = admittedInteriorPoint;
    out.normalLocal = cross / out.crossingSine;
    out.status = MeleeCutPlaneStatus::ModelCandidate;
    return out;
}

} // namespace mdojo
