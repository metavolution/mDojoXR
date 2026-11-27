#pragma once

// D2b foundation: pure, shell-only initial fragment states from one completed
// modeled cut. No arena spawn, time integration, contacts, GPU mesh allocation,
// or claim of measured severance. One equal-and-opposite impulse applied at a
// SHARED cut point adds explicitly modeled fracture energy while conserving
// total linear and angular momentum about the original shell centroid.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "gameplay/combat/MeleeModeledCutAdmission.h"

namespace mdojo {

struct MeleeFragmentLaunchPolicy {
    static constexpr double kMaximumLinearSpeedMps = 100.0;
    static constexpr double kMaximumAngularSpeedRadiansPerSecond = 300.0;
    static constexpr double kMaximumSeparationImpulseNs = 10.0;
    static constexpr double kMomentumRelativeTolerance = 1.0e-6;
};

enum class MeleeFragmentLaunchStatus : std::uint8_t {
    Unavailable, InvalidInput, InvalidMass, ConservationMismatch, PreparedShellOnly
};

struct MeleeFragmentInitialState {
    double massKg = 0.0;
    glm::dvec3 centerWorldM{0.0};
    // Render mesh vertices are still authored in body-local space: subtract
    // this centroid before applying orientation and centerWorld placement.
    glm::dvec3 centroidBodyLocalM{0.0};
    glm::dquat orientationWorld{1.0, 0.0, 0.0, 0.0};
    glm::dvec3 linearVelocityWorldMps{0.0};
    glm::dvec3 angularVelocityWorldRadps{0.0};
    glm::dmat3 inertiaWorldKgM2{0.0};
};

struct MeleeFragmentLaunch {
    MeleeFragmentLaunchStatus status = MeleeFragmentLaunchStatus::Unavailable;
    MeleeFragmentInitialState positive{}, negative{};
    double modeledSeparationImpulseNs = 0.0;
    [[nodiscard]] bool complete() const noexcept {
        return status == MeleeFragmentLaunchStatus::PreparedShellOnly;
    }
};

// Body velocity is defined AT the original shell's centre of mass (rather
// than at the GLB/node origin). The input is explicit simulation data, not
// inferred from missing XR frames. A zero separation impulse is a valid
// inherited-velocity baseline.
[[nodiscard]] inline MeleeFragmentLaunch prepareMeleeFragmentLaunch(
    const MeleeModeledCutAdmission& admission,
    const MeleeFragmentMassPair& masses,
    MeleeSolidPose bodyPose,
    const glm::dvec3& sourceCenterVelocityWorldMps,
    const glm::dvec3& sourceAngularVelocityWorldRadps,
    double separationImpulseNs) noexcept {
    using namespace melee_fragment_mass_detail;
    MeleeFragmentLaunch out;
    if (!admission.candidate()) return out;
    out.status = MeleeFragmentLaunchStatus::InvalidInput;
    if (!normalizeMeleeSolidPose(bodyPose) ||
        !finiteMeleeVector(sourceCenterVelocityWorldMps) ||
        !finiteMeleeVector(sourceAngularVelocityWorldRadps) ||
        !std::isfinite(separationImpulseNs) || separationImpulseNs < 0.0 ||
        separationImpulseNs > MeleeFragmentLaunchPolicy::kMaximumSeparationImpulseNs ||
        glm::length(sourceCenterVelocityWorldMps) >
            MeleeFragmentLaunchPolicy::kMaximumLinearSpeedMps ||
        glm::length(sourceAngularVelocityWorldRadps) >
            MeleeFragmentLaunchPolicy::kMaximumAngularSpeedRadiansPerSecond ||
        !finiteMeleeVector(admission.modeledPlane.pointLocal) ||
        !finiteMeleeVector(admission.modeledPlane.normalLocal)) return out;
    out.status = MeleeFragmentLaunchStatus::InvalidMass;
    if (!masses.complete() || !std::isfinite(masses.source.massKg) ||
        masses.source.massKg <= 0.0 ||
        masses.sourceActorLifetime != admission.actorLifetime ||
        masses.sourceAttackId != admission.attackId ||
        glm::length(masses.sourcePlanePointLocal - admission.modeledPlane.pointLocal) > 1.0e-8 ||
        glm::length(masses.sourcePlaneNormalLocal - admission.modeledPlane.normalLocal) > 1.0e-5 ||
        std::abs(masses.source.massKg - admission.shellOnlyVirtualMassKg) >
            masses.source.massKg * MeleeFragmentMassPolicy::kRelativeConservationTolerance)
        return out;
    const glm::dmat3 rotation = glm::mat3_cast(bodyPose.orientation);
    const glm::dvec3 normalWorld = rotation * admission.modeledPlane.normalLocal;
    const double norm = glm::length(normalWorld);
    if (!std::isfinite(norm) || std::abs(norm - 1.0) > 1.0e-5) {
        out.status = MeleeFragmentLaunchStatus::InvalidInput;
        return out;
    }
    const glm::dvec3 sourceCenterWorld = bodyPose.position +
        rotation * masses.source.centroidLocalM;
    const glm::dvec3 impulse = normalWorld * separationImpulseNs;
    const glm::dvec3 cutPointWorld = bodyPose.position +
        rotation * admission.modeledPlane.pointLocal;
    auto makeHalf = [&](const MeleeFragmentMassProperties& half, double sign,
                        MeleeFragmentInitialState& dest) noexcept -> bool {
        if (half.massKg <= 0.0 || !positiveInertia(half.inertiaAtCentroidLocalKgM2))
            return false;
        dest.massKg = half.massKg;
        dest.centroidBodyLocalM = half.centroidLocalM;
        dest.orientationWorld = bodyPose.orientation;
        dest.centerWorldM = bodyPose.position + rotation * half.centroidLocalM;
        dest.inertiaWorldKgM2 = rotation * half.inertiaAtCentroidLocalKgM2 *
            glm::transpose(rotation);
        const glm::dvec3 forceImpulse = impulse * sign;
        dest.linearVelocityWorldMps = sourceCenterVelocityWorldMps +
            glm::cross(sourceAngularVelocityWorldRadps,
                       dest.centerWorldM - sourceCenterWorld) + forceImpulse / half.massKg;
        dest.angularVelocityWorldRadps = sourceAngularVelocityWorldRadps +
            glm::inverse(dest.inertiaWorldKgM2) *
            glm::cross(cutPointWorld - dest.centerWorldM, forceImpulse);
        return finiteMeleeVector(dest.centerWorldM) &&
               finiteMeleeVector(dest.linearVelocityWorldMps) &&
               finiteMeleeVector(dest.angularVelocityWorldRadps) &&
               finiteMatrix(dest.inertiaWorldKgM2) &&
               glm::length(dest.linearVelocityWorldMps) <=
                   MeleeFragmentLaunchPolicy::kMaximumLinearSpeedMps &&
               glm::length(dest.angularVelocityWorldRadps) <=
                   MeleeFragmentLaunchPolicy::kMaximumAngularSpeedRadiansPerSecond;
    };
    if (!makeHalf(masses.positive, +1.0, out.positive) ||
        !makeHalf(masses.negative, -1.0, out.negative)) return out;

    out.status = MeleeFragmentLaunchStatus::ConservationMismatch;
    const auto linearMomentum = out.positive.massKg * out.positive.linearVelocityWorldMps +
                                out.negative.massKg * out.negative.linearVelocityWorldMps;
    const auto expectedLinear = masses.source.massKg * sourceCenterVelocityWorldMps;
    auto angularContribution = [&](const MeleeFragmentInitialState& fragment) noexcept {
        const auto radius = fragment.centerWorldM - sourceCenterWorld;
        return fragment.inertiaWorldKgM2 * fragment.angularVelocityWorldRadps +
            glm::cross(radius, fragment.massKg *
                (fragment.linearVelocityWorldMps - sourceCenterVelocityWorldMps));
    };
    const auto angularMomentum = angularContribution(out.positive) +
                                 angularContribution(out.negative);
    const auto sourceInertiaWorld = rotation * masses.source.inertiaAtCentroidLocalKgM2 *
                                    glm::transpose(rotation);
    const auto expectedAngular = sourceInertiaWorld * sourceAngularVelocityWorldRadps;
    const double linearScale = std::max(1.0, glm::length(expectedLinear));
    const double angularScale = std::max(1.0, glm::length(expectedAngular));
    if (glm::length(linearMomentum - expectedLinear) >
            MeleeFragmentLaunchPolicy::kMomentumRelativeTolerance * linearScale ||
        glm::length(angularMomentum - expectedAngular) >
            MeleeFragmentLaunchPolicy::kMomentumRelativeTolerance * angularScale)
        return out;
    out.modeledSeparationImpulseNs = separationImpulseNs;
    out.status = MeleeFragmentLaunchStatus::PreparedShellOnly;
    return out;
}

} // namespace mdojo
