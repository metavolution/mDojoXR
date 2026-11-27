#pragma once

// B2c: the one cold-selected authority for a melee actor. ExactSolidsResearch
// is intentionally arena-local and is not a public Basic/Mixed selection or a
// clean-cut grading policy. No renderer, persistence, heap, or random input.
#include <cmath>
#include <cstdint>

#include "gameplay/combat/MeleeSolidObservation.h"

namespace mdojo {

enum class MeleeCollisionAuthority : std::uint8_t {
    LegacySphere,
    ExactSolidsResearch
};

enum class MeleeExactAction : std::uint8_t {
    Continue,
    StopCoreUngraded,
    StopAssistedUngraded,
    PlayerContact,
    CancelUncertain
};

struct MeleeExactDecision {
    MeleeExactAction action = MeleeExactAction::CancelUncertain;
    double contactFraction = 1.0; // accepted whole-step clock, not a local substep
    MeleeSolidPose pose{};
    glm::dvec3 point{0.0};

    [[nodiscard]] bool contact() const noexcept {
        return action == MeleeExactAction::StopCoreUngraded ||
               action == MeleeExactAction::StopAssistedUngraded ||
               action == MeleeExactAction::PlayerContact;
    }
};

// Only committed lunges cause damage or defensive neutralization in this first
// opt-in policy. Idle/rev/recover exact contacts remain readable observations:
// being near an uncommitted actor must not introduce surprise player damage.
// Contact in a dash stops the attack, never kills the actor or awards a cut.
[[nodiscard]] inline MeleeExactDecision decideMeleeExactContact(
    MeleeRotorPhase phase, const MeleeSolidObservation& observation) noexcept {
    MeleeExactDecision out;
    if (phase != MeleeRotorPhase::Dash) {
        out.action = MeleeExactAction::Continue;
        return out;
    }
    if (!observation.sampled || observation.phase != phase) return out;
    const MeleeSolidContact* witness = nullptr;
    switch (observation.kind) {
    case MeleeSolidObservationKind::NoContact:
        out.action = MeleeExactAction::Continue;
        return out;
    case MeleeSolidObservationKind::BladeCore:
        out.action = MeleeExactAction::StopCoreUngraded;
        witness = &observation.blade;
        break;
    case MeleeSolidObservationKind::BladeAssisted:
        out.action = MeleeExactAction::StopAssistedUngraded;
        witness = &observation.blade;
        break;
    case MeleeSolidObservationKind::Head:
        out.action = MeleeExactAction::PlayerContact;
        witness = &observation.head;
        break;
    case MeleeSolidObservationKind::Indeterminate:
    case MeleeSolidObservationKind::Unavailable:
        return out;
    }
    if (!witness || !witness->contact() ||
        !std::isfinite(witness->timeUpper) || !std::isfinite(witness->timeLower) ||
        witness->timeLower < 0.0 || witness->timeUpper > 1.0 ||
        witness->timeLower > witness->timeUpper ||
        !finiteMeleeVector(witness->witness.solidPoint) ||
        !finiteMeleeVector(witness->bodyAtContact.position)) {
        return {};
    }
    out.contactFraction = witness->timeUpper;
    out.pose = witness->bodyAtContact;
    out.point = witness->witness.solidPoint;
    return out;
}

} // namespace mdojo
