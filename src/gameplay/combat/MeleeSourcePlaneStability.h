#pragma once

// C2b: finite consensus of SOURCE-ENDPOINT blade axes / relative point chords.
// A stable result means those observations agree WITHIN A CHOSEN LINEAR/SLERP
// MODEL; it is neither measured continuous movement nor a severance verdict.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "gameplay/combat/MeleeCutPlane.h"
#include "gameplay/combat/MeleeSourceSweep.h"

namespace mdojo {

struct MeleeSourcePlanePolicy {
    static constexpr double kMinimumChordForDirectionM = 0.008;
    static constexpr double kMinimumCrossingSine = 0.20;
    static constexpr double kMinimumAxisDot = 0.9659258262890683; // cos 15 degrees
    static constexpr double kMinimumNormalDot = 0.9659258262890683;
    static constexpr double kMinimumProposalDot = 0.9396926207859084; // cos 20 degrees
};

enum class MeleeSourcePlaneStatus : std::uint8_t {
    Unavailable, InsufficientEndpointDirections, UnderresolvedSource,
    InconsistentDirection, StableInterpolationModel
};

struct MeleeSourcePlaneStability {
    std::uint8_t directionalSegments = 0;
    bool directionRejected = false;
    glm::dvec3 referenceNormalLocal{0.0};
    double maximumAxisDeviationRad = 0.0;
    double maximumNormalDeviationRad = 0.0;
    MeleeSourcePlaneStatus status = MeleeSourcePlaneStatus::Unavailable;

    void observe(const MeleeSourceSweep& sweep,
                 const glm::dvec3& previousBladeAxisLocal,
                 const glm::dvec3& currentBladeAxisLocal,
                 const glm::dvec3& fromPointLocal,
                 const glm::dvec3& toPointLocal,
                 bool touchesAdmittedInterior) noexcept {
        if (!touchesAdmittedInterior) return;
        if (!sweep.boundedModel()) {
            status = MeleeSourcePlaneStatus::UnderresolvedSource;
            return;
        }
        if (directionRejected) return;
        const double previousLength = glm::length(previousBladeAxisLocal);
        const double currentLength = glm::length(currentBladeAxisLocal);
        const auto travel = toPointLocal - fromPointLocal;
        const double travelLength = glm::length(travel);
        if (!finiteMeleeVector(previousBladeAxisLocal) ||
            !finiteMeleeVector(currentBladeAxisLocal) || !finiteMeleeVector(travel) ||
            !std::isfinite(previousLength) || !std::isfinite(currentLength) ||
            !std::isfinite(travelLength) || previousLength <= 1.0e-10 ||
            currentLength <= 1.0e-10) {
            directionRejected = true;
            status = MeleeSourcePlaneStatus::InconsistentDirection;
            return;
        }
        const auto before = previousBladeAxisLocal / previousLength;
        const auto after = currentBladeAxisLocal / currentLength;
        const double axisDot = std::clamp(glm::dot(before, after), -1.0, 1.0);
        maximumAxisDeviationRad = std::max(maximumAxisDeviationRad,
                                           std::acos(axisDot));
        if (axisDot < MeleeSourcePlanePolicy::kMinimumAxisDot) {
            directionRejected = true;
            status = MeleeSourcePlaneStatus::InconsistentDirection;
            return;
        }
        if (travelLength < MeleeSourcePlanePolicy::kMinimumChordForDirectionM) return;
        const auto normal = glm::cross(after, travel / travelLength);
        const double sine = glm::length(normal);
        if (!std::isfinite(sine) ||
            sine < MeleeSourcePlanePolicy::kMinimumCrossingSine) {
            directionRejected = true;
            status = MeleeSourcePlaneStatus::InconsistentDirection;
            return;
        }
        const auto oriented = normal / sine;
        if (directionalSegments == 0) referenceNormalLocal = oriented;
        else {
            const double dot = std::clamp(glm::dot(referenceNormalLocal, oriented), -1.0, 1.0);
            maximumNormalDeviationRad = std::max(maximumNormalDeviationRad, std::acos(dot));
            if (dot < MeleeSourcePlanePolicy::kMinimumNormalDot) {
                directionRejected = true;
                status = MeleeSourcePlaneStatus::InconsistentDirection;
                return;
            }
        }
        if (directionalSegments != 0xff) ++directionalSegments;
    }

    void finalize(const MeleeCutPlaneProposal& proposal,
                  const MeleeSourceSweepSummary& source) noexcept {
        if (!source.whollyBounded()) {
            status = MeleeSourcePlaneStatus::UnderresolvedSource;
            return;
        }
        if (directionRejected) {
            status = MeleeSourcePlaneStatus::InconsistentDirection;
            return;
        }
        if (proposal.status != MeleeCutPlaneStatus::ModelCandidate ||
            directionalSegments < 2) {
            status = MeleeSourcePlaneStatus::InsufficientEndpointDirections;
            return;
        }
        const double alignment = glm::dot(referenceNormalLocal, proposal.normalLocal);
        if (!std::isfinite(alignment) ||
            alignment < MeleeSourcePlanePolicy::kMinimumProposalDot) {
            status = MeleeSourcePlaneStatus::InconsistentDirection;
            return;
        }
        status = MeleeSourcePlaneStatus::StableInterpolationModel;
    }
};

} // namespace mdojo
