#pragma once

#include "gameplay/SaberImpactMotion.h"
#include "gameplay/SaberImpactPolicy.h"

namespace mdojo {

enum class SaberResponseStatus { InvalidInput, NoImpulse, Applied };

struct SaberImpactResponse {
    SaberResponseStatus status = SaberResponseStatus::InvalidInput;
    glm::vec3 velocity{0.0f};
    glm::vec3 impulseNs{0.0f};
    float impulseMagnitudeNs = 0.0f;
    float incomingEnergyJ = 0.0f;
    float outgoingEnergyJ = 0.0f;
    float energyChangeJ = 0.0f;
};

// Prescribed kinematic, frictionless surface. In its rest frame the tangential
// velocity is unchanged and the approaching normal component becomes -e*w_n.
// The mass cancels from velocity, but defines virtual impulse/energy units.
[[nodiscard]] inline SaberImpactResponse solveSaberImpact(
    const glm::vec3& velocity, const glm::vec3& surfaceVelocity,
    const glm::vec3& outwardNormal,
    float restitution = SaberImpactPolicy::kRestitution,
    float massKg = SaberImpactPolicy::kBoltMassKg) noexcept {
    SaberImpactResponse out;
    const float normal2 = glm::dot(outwardNormal, outwardNormal);
    if (!finiteSaberVector(velocity) || !finiteSaberVector(surfaceVelocity) ||
        !finiteSaberVector(outwardNormal) || !std::isfinite(normal2) ||
        std::abs(normal2 - 1.0f) > 0.002f ||
        !std::isfinite(restitution) || restitution < 0.0f || restitution > 1.0f ||
        !std::isfinite(massKg) || massKg <= 0.0f) return out;
    const glm::vec3 n = outwardNormal / std::sqrt(normal2);
    const float closing = glm::dot(velocity - surfaceVelocity, n);
    if (!std::isfinite(closing)) return out;
    out.velocity = velocity;
    out.incomingEnergyJ = 0.5f * massKg * glm::dot(velocity, velocity);
    out.outgoingEnergyJ = out.incomingEnergyJ;
    out.status = SaberResponseStatus::NoImpulse;
    if (closing < -SaberImpactPolicy::kClosingToleranceMps) {
        const float deltaSpeed = -(1.0f + restitution) * closing;
        out.velocity = velocity + deltaSpeed * n;
        out.impulseMagnitudeNs = massKg * deltaSpeed;
        out.impulseNs = out.impulseMagnitudeNs * n;
        out.outgoingEnergyJ = 0.5f * massKg * glm::dot(out.velocity, out.velocity);
        out.energyChangeJ = out.outgoingEnergyJ - out.incomingEnergyJ;
        out.status = SaberResponseStatus::Applied;
    }
    if (!finiteSaberVector(out.velocity) || !finiteSaberVector(out.impulseNs) ||
        !std::isfinite(out.impulseMagnitudeNs) || !std::isfinite(out.incomingEnergyJ) ||
        !std::isfinite(out.outgoingEnergyJ) || !std::isfinite(out.energyChangeJ)) return {};
    return out;
}

}  // namespace mdojo
