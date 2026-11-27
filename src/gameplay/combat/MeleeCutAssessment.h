#pragma once

// C2c0: a single bounded, read-only interpretation of the C1/C2 research trace.
// This is an OBSERVATIONAL verdict, NOT a cut/kill/scoring authorization.
// In particular, a bounded source-conditioned interpolation does not measure
// continuous motion between XR samples or establish physical severance.

#include <cmath>
#include <cstdint>

#include "gameplay/combat/MeleeCutTraversal.h"

namespace mdojo {

enum class MeleeCutObservationVerdict : std::uint8_t {
    Unavailable,
    Observing,
    ContinuityLost,
    ExpiredUngraded,
    CapacityExceeded,
    SameSideWithdrawal,
    SeparationUnresolved,
    ModeledOppositeSideUnderresolved,
    ModeledOppositeSideInconsistent,
    ModeledOppositeSideQualified
};

enum class MeleeCutEvidenceBasis : std::uint8_t {
    None,
    SourcePointObservation,
    SourceEndpointsWithChordFaceModel,
    BoundedPhaseInterpolationModel
};

struct MeleeCutAssessment {
    MeleeCutObservationVerdict verdict = MeleeCutObservationVerdict::Unavailable;
    MeleeCutEvidenceBasis basis = MeleeCutEvidenceBasis::None;
    std::uint64_t actorLifetime = 0;
    std::uint64_t attackId = 0;
    std::uint8_t retainedSamples = 0;
    std::uint8_t sourceIntervals = 0;
    MeleeShellExitTopology modeledExit = MeleeShellExitTopology::Unresolved;
    MeleeSourcePlaneStatus planeStatus = MeleeSourcePlaneStatus::Unavailable;
    MeleeCutPlaneProposal plane{};

    [[nodiscard]] bool terminal() const noexcept {
        return verdict != MeleeCutObservationVerdict::Unavailable &&
               verdict != MeleeCutObservationVerdict::Observing;
    }
    [[nodiscard]] bool boundedModeledPreviewEligible() const noexcept {
        return verdict == MeleeCutObservationVerdict::ModeledOppositeSideQualified &&
               basis == MeleeCutEvidenceBasis::BoundedPhaseInterpolationModel;
    }
};

// Evaluate only retained facts. No new samples, solver work, mutable gameplay,
// allocation or persistence. Source endpoints prove sampled poses; face
// identities and the plane remain properties of the declared chord model.
[[nodiscard]] inline MeleeCutAssessment assessMeleeCutTrace(
    const MeleeCutTrace& trace) noexcept {
    MeleeCutAssessment out;
    if (trace.kind == MeleeCutTraceKind::None) return out;
    out.actorLifetime = trace.actorLifetime;
    out.attackId = trace.attackId;
    out.retainedSamples = trace.count;
    out.sourceIntervals = trace.sourceSweep.sourceIntervals;
    out.modeledExit = trace.exitTopology;
    out.planeStatus = trace.planeStability.status;
    out.basis = trace.sawInterior ? MeleeCutEvidenceBasis::SourcePointObservation
                                  : MeleeCutEvidenceBasis::None;
    if (trace.actorLifetime == 0 || trace.attackId == 0 ||
        trace.count > MeleeCutTrace::kMaxSamples ||
        !std::isfinite(trace.observedSourceSeconds) ||
        trace.observedSourceSeconds < 0.0 ||
        trace.observedSourceSeconds > MeleeCutTrace::kMaxSourceSeconds + 1.0e-9) {
        out.verdict = MeleeCutObservationVerdict::ContinuityLost;
        return out;
    }
    switch (trace.kind) {
    case MeleeCutTraceKind::None: return out;
    case MeleeCutTraceKind::Candidate:
    case MeleeCutTraceKind::ModelInteriorCandidate:
    case MeleeCutTraceKind::InteriorWitness:
        out.verdict = MeleeCutObservationVerdict::Observing;
        return out;
    case MeleeCutTraceKind::ContinuityLost:
        out.verdict = MeleeCutObservationVerdict::ContinuityLost;
        return out;
    case MeleeCutTraceKind::ExpiredUngraded:
        out.verdict = MeleeCutObservationVerdict::ExpiredUngraded;
        return out;
    case MeleeCutTraceKind::CapacityExceeded:
        out.verdict = MeleeCutObservationVerdict::CapacityExceeded;
        return out;
    case MeleeCutTraceKind::SameSideWithdrawal:
        out.verdict = trace.sawInterior &&
            trace.exitTopology == MeleeShellExitTopology::SameFaceWithdrawal
            ? MeleeCutObservationVerdict::SameSideWithdrawal
            : MeleeCutObservationVerdict::SeparationUnresolved;
        out.basis = MeleeCutEvidenceBasis::SourceEndpointsWithChordFaceModel;
        return out;
    case MeleeCutTraceKind::SeparatedAfterInterior:
        out.verdict = MeleeCutObservationVerdict::SeparationUnresolved;
        out.basis = MeleeCutEvidenceBasis::SourceEndpointsWithChordFaceModel;
        return out;
    case MeleeCutTraceKind::ModelTwoSidedCandidate:
        break;
    }
    out.basis = MeleeCutEvidenceBasis::SourceEndpointsWithChordFaceModel;
    out.verdict = MeleeCutObservationVerdict::ModeledOppositeSideUnderresolved;
    if (!trace.sawInterior || !trace.haveAdmittedInteriorAxis ||
        !std::isfinite(trace.maxEndpointInteriorDepthM) ||
        trace.maxEndpointInteriorDepthM < MeleeShellCrossingPolicy::kMinimumInteriorDepthM ||
        trace.exitTopology != MeleeShellExitTopology::ThroughShellChordModel ||
        trace.modeledEntry.status != MeleeShellFaceStatus::FaceWitness ||
        trace.modeledExit.status != MeleeShellFaceStatus::FaceWitness ||
        trace.modeledEntry.face == trace.modeledExit.face ||
        !trace.sourceSweep.whollyBounded() ||
        trace.planeProposal.status != MeleeCutPlaneStatus::ModelCandidate)
        return out;
    if (trace.planeStability.status != MeleeSourcePlaneStatus::StableInterpolationModel) {
        out.verdict = trace.planeStability.status == MeleeSourcePlaneStatus::InconsistentDirection
            ? MeleeCutObservationVerdict::ModeledOppositeSideInconsistent
            : MeleeCutObservationVerdict::ModeledOppositeSideUnderresolved;
        return out;
    }
    const auto& p = trace.planeProposal;
    const double norm2 = glm::dot(p.normalLocal, p.normalLocal);
    if (!finiteMeleeVector(p.pointLocal) || !finiteMeleeVector(p.normalLocal) ||
        !std::isfinite(norm2) || std::abs(norm2 - 1.0) > 1.0e-5 ||
        !std::isfinite(p.modeledTravelM) || p.modeledTravelM <= 0.0)
        return out;
    out.plane = p;
    out.basis = MeleeCutEvidenceBasis::BoundedPhaseInterpolationModel;
    out.verdict = MeleeCutObservationVerdict::ModeledOppositeSideQualified;
    return out;
}

} // namespace mdojo
