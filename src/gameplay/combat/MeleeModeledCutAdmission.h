#pragma once

// C2c1: one explicit gameplay-vs-observation boundary for proposed modeled
// buzzsaw cuts. All facts are already completed and read-only. The opt-in
// policy describes a hypothetical ARCADE cut based on source-conditioned
// interpolation; it never asserts a continuously observed physical cut.
//
// Admitted here means a pure candidate that the existing CombatArena may now
// commit under a separately enabled, deliberately fictional color-only rule.
// This helper NEVER kills an actor, scores a hit, emits a cue, publishes
// graphics, or mutates session evidence; the arena remains the sole owner.

#include <cstdint>

#include "gameplay/combat/MeleeFragmentMassProperties.h"

namespace mdojo {

enum class MeleeModeledCutRule : std::uint8_t {
    Disabled,             // default, including all current Basic gameplay
    ResearchArcadeCandidate, // pure, read-side approval only; NEVER mutates an actor
    ResearchArcadeColorCommit // separate live research rule, never a physical-cut claim
};

enum class MeleeModeledCutStatus : std::uint8_t {
    Disabled,
    Unavailable,
    StaleActorOrAttack,
    AttackNotResolvedIntercept,
    InadequateSourceModel,
    IncompleteShellGeometry,
    InvalidMassProperties,
    AdmittedResearchArcadeCandidate
};

struct MeleeModeledCutOwnerFacts {
    std::uint64_t actorLifetime = 0;
    std::uint64_t attackId = 0;
    bool liveBuzzsaw = false;
    bool exactResearchAuthority = false;
    bool resolvedPhysicalIntercept = false;
    bool attackTransactionQuiescent = false;
};

struct MeleeModeledCutAdmission {
    MeleeModeledCutStatus status = MeleeModeledCutStatus::Unavailable;
    MeleeCutEvidenceBasis evidence = MeleeCutEvidenceBasis::None;
    std::uint64_t actorLifetime = 0;
    std::uint64_t attackId = 0;
    MeleeCutPlaneProposal modeledPlane{};
    double shellOnlyVirtualMassKg = 0.0;

    [[nodiscard]] bool candidate() const noexcept {
        return status == MeleeModeledCutStatus::AdmittedResearchArcadeCandidate;
    }
};

[[nodiscard]] inline MeleeModeledCutAdmission assessModeledCutAdmission(
    MeleeModeledCutRule rule, const MeleeModeledCutOwnerFacts& owner,
    const MeleeCutAssessment& observation, const MeleeShellSplitPreview& split,
    const MeleeFragmentMassPair& masses) noexcept {
    MeleeModeledCutAdmission out;
    out.status = MeleeModeledCutStatus::Disabled;
    if (rule != MeleeModeledCutRule::ResearchArcadeCandidate) return out;
    out.status = MeleeModeledCutStatus::Unavailable;
    if (!owner.exactResearchAuthority || !owner.liveBuzzsaw) return out;
    out.status = MeleeModeledCutStatus::StaleActorOrAttack;
    if (owner.actorLifetime == 0 || owner.attackId == 0 ||
        owner.actorLifetime != observation.actorLifetime ||
        owner.attackId != observation.attackId) return out;
    out.actorLifetime = owner.actorLifetime;
    out.attackId = owner.attackId;
    out.status = MeleeModeledCutStatus::AttackNotResolvedIntercept;
    if (!owner.resolvedPhysicalIntercept || !owner.attackTransactionQuiescent) return out;
    out.status = MeleeModeledCutStatus::InadequateSourceModel;
    if (!observation.terminal() || !observation.boundedModeledPreviewEligible())
        return out;
    out.status = MeleeModeledCutStatus::IncompleteShellGeometry;
    if (!split.complete() || split.sharedCutVertices < 3 ||
        split.positive.vertexCount < 4 || split.negative.vertexCount < 4 ||
        split.sourceActorLifetime != owner.actorLifetime ||
        split.sourceAttackId != owner.attackId ||
        !finiteMeleeVector(split.sourcePlanePointLocal) ||
        !finiteMeleeVector(split.sourcePlaneNormalLocal) ||
        glm::length(split.sourcePlanePointLocal - observation.plane.pointLocal) > 1.0e-8 ||
        glm::length(split.sourcePlaneNormalLocal - observation.plane.normalLocal) > 1.0e-5)
        return out;
    out.status = MeleeModeledCutStatus::InvalidMassProperties;
    if (!masses.complete() || masses.source.massKg <= 0.0 ||
        masses.positive.massKg <= 0.0 || masses.negative.massKg <= 0.0 ||
        masses.sourceActorLifetime != split.sourceActorLifetime ||
        masses.sourceAttackId != split.sourceAttackId ||
        !finiteMeleeVector(masses.sourcePlanePointLocal) ||
        !finiteMeleeVector(masses.sourcePlaneNormalLocal) ||
        glm::length(masses.sourcePlanePointLocal - split.sourcePlanePointLocal) > 1.0e-10 ||
        glm::length(masses.sourcePlaneNormalLocal - split.sourcePlaneNormalLocal) > 1.0e-10)
        return out;
    out.evidence = MeleeCutEvidenceBasis::BoundedPhaseInterpolationModel;
    out.modeledPlane = observation.plane;
    out.shellOnlyVirtualMassKg = masses.source.massKg;
    out.status = MeleeModeledCutStatus::AdmittedResearchArcadeCandidate;
    return out;
}

} // namespace mdojo
