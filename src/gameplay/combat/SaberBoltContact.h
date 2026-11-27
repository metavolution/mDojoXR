#pragma once

// Pure earliest contact between a linearly traveling bolt sphere and a rigidly
// interpolated blade capsule. No score, impulse, assistance or renderer owner.
// Exhausted numerical work is explicitly Unresolved, never a fabricated miss.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include "gameplay/SaberImpactMotion.h"

namespace mdojo {

struct SaberContactShape {
    float emitterOffset = SaberGeometry::kEmitterOffsetFromGrip;
    float bladeLength = SaberGeometry::kBladeLength;
    float bladeRadius = SaberGeometry::kCoreRadius;
    float boltRadius = 0.03f;
    SaberContactMode mode = SaberContactMode::MinimalForgiveness;

    [[nodiscard]] float effectiveBladeRadius() const noexcept {
        return mode == SaberContactMode::BladeOnly ? bladeRadius :
            std::max(bladeRadius, saberContactRadius(mode));
    }
};

enum class SaberContactStatus : uint8_t {
    NoContact, Contact, InitialOverlap, Unresolved, InvalidInput,
};

struct SaberBoltContact {
    SaberContactStatus status = SaberContactStatus::InvalidInput;
    float timeFraction = 0.0f;       // normalized interval, not wall/rules time
    float bladeFraction = 0.0f;      // emitter 0 -> tip 1
    glm::vec3 projectileCenter{0.0f};
    glm::vec3 bladeCenterlinePoint{0.0f};
    glm::vec3 surfacePoint{0.0f};
    glm::vec3 normal{0.0f};          // blade -> projectile, unit when valid
    glm::vec3 gripPosition{0.0f};
    uint32_t distanceEvaluations = 0;
    bool normalValid = false;
    bool assistedContact = false;
};

struct SaberContactBudget {
    static constexpr uint32_t kMaxAdvances = 32;
    static constexpr uint32_t kMaxRefinements = 8;
    static constexpr uint32_t kMaxEvaluations = kMaxAdvances + kMaxRefinements + 1;
    static constexpr float kDistanceTolerance = 0.0001f; // 0.1 mm
};

inline SaberSegment rigidSaberSegmentAt(const SaberGripPose& previous,
                                      const SaberGripPose& current,
                                      const SaberContactShape& shape,
                                      float fraction) noexcept {
    const auto rotation = glm::normalize(glm::slerp(previous.orientation, current.orientation, fraction));
    const glm::vec3 forward = rotation * glm::vec3(0.0f, 0.0f, -1.0f);
    const glm::vec3 grip = glm::mix(previous.position, current.position, fraction);
    const glm::vec3 base = grip + forward * shape.emitterOffset;
    return {base, base + forward * shape.bladeLength};
}

[[nodiscard]] inline SaberBoltContact querySaberBoltContact(
    SaberGripPose previous, SaberGripPose current,
    const glm::vec3& boltStart, const glm::vec3& boltEnd,
    const SaberContactShape& shape = {}) noexcept {
    SaberBoltContact result;
    if (shape.mode != SaberContactMode::MinimalForgiveness &&
        shape.mode != SaberContactMode::BladeOnly) return result;
    if (!normalizeSaberGripPose(previous) || !normalizeSaberGripPose(current) ||
        !finiteSaberVector(boltStart) || !finiteSaberVector(boltEnd) ||
        !std::isfinite(shape.emitterOffset) || shape.emitterOffset < 0.0f ||
        !std::isfinite(shape.bladeLength) || shape.bladeLength <= 0.0f ||
        !std::isfinite(shape.bladeRadius) || shape.bladeRadius < 0.0f ||
        !std::isfinite(shape.boltRadius) || shape.boltRadius < 0.0f) return result;
    if (glm::dot(previous.orientation, current.orientation) < 0.0f) {
        current.orientation = -current.orientation;
    }
    const float contactBladeRadius = shape.effectiveBladeRadius();
    const float radius = contactBladeRadius + shape.boltRadius;
    // Lipschitz bound for distance versus normalized time: translation plus
    // angular travel times reach, not endpoint displacement (which misses arcs).
    const glm::vec3 rotationTravel = saberRotationVector(previous.orientation, current.orientation);
    const float angle = glm::length(rotationTravel);
    const float reach = shape.emitterOffset + shape.bladeLength + contactBladeRadius;
    const float travelBound = glm::length(boltEnd - boltStart) +
        glm::length(current.position - previous.position) + angle * reach;
    if (!std::isfinite(radius) || radius <= 0.0f || !std::isfinite(reach) ||
        !std::isfinite(travelBound)) return result;

    auto distanceAt = [&](float t) {
        ++result.distanceEvaluations;
        result.timeFraction = t;
        result.gripPosition = glm::mix(previous.position, current.position, t);
        result.projectileCenter = glm::mix(boltStart, boltEnd, t);
        const SaberSegment blade = rigidSaberSegmentAt(previous, current, shape, t);
        const glm::vec3 axis = blade.tip - blade.base;
        const float axisLength2 = glm::dot(axis, axis);
        if (!std::isfinite(axisLength2) || axisLength2 <= 1.0e-12f) {
            return std::numeric_limits<float>::quiet_NaN();
        }
        result.bladeFraction = glm::clamp(
            glm::dot(result.projectileCenter - blade.base, axis) / axisLength2, 0.0f, 1.0f);
        result.bladeCenterlinePoint = blade.base + result.bladeFraction * axis;
        const glm::vec3 delta = result.projectileCenter - result.bladeCenterlinePoint;
        const float distance = glm::length(delta);
        result.normalValid = std::isfinite(distance) && distance > 1.0e-7f;
        result.normal = result.normalValid ? delta / distance : glm::vec3(0.0f);
        result.surfacePoint = result.bladeCenterlinePoint + contactBladeRadius * result.normal;
        result.assistedContact = distance > shape.bladeRadius + shape.boltRadius +
            SaberContactBudget::kDistanceTolerance;
        return distance - radius;
    };

    float time = 0.0f;
    float outsideTime = 0.0f;
    constexpr float tolerance = SaberContactBudget::kDistanceTolerance;
    for (uint32_t i = 0; i < SaberContactBudget::kMaxAdvances; ++i) {
        float gap = distanceAt(time);
        if (!std::isfinite(gap)) { result.status = SaberContactStatus::InvalidInput; return result; }
        if (gap <= tolerance) {
            if (gap > 0.0f) {
                // Both policies require the declared capsule, not a numerical
                // tolerance shell. Proximity is only a trigger for an overlap
                // probe; resolving a skin normal early biases reflected angles.
                // An uncertain tangent remains Unresolved, not an invented hit.
                outsideTime = time;
                if (travelBound <= 0.0f || time == 1.0f) {
                    result.status = SaberContactStatus::NoContact;
                    return result;
                }
                // At an oblique hit, total travel is much larger than the
                // normal closing travel. Size the small overlap probe by that
                // local derivative; using the bound can stop short of entry.
                const glm::vec3 surfaceTravel = current.position - previous.position +
                    glm::cross(rotationTravel, result.surfacePoint - result.gripPosition);
                const float closingTravel = -glm::dot(
                    boltEnd - boltStart - surfaceTravel, result.normal);
                if (!std::isfinite(closingTravel) || closingTravel <= 1.0e-8f) {
                    result.status = SaberContactStatus::Unresolved;
                    return result;
                }
                time = std::min(1.0f, time + 2.0f * tolerance / closingTravel);
                gap = distanceAt(time);
                if (!std::isfinite(gap)) return result;
                if (gap > 0.0f) {
                    result.status = SaberContactStatus::Unresolved;
                    return result;
                }
            }
            if (time == 0.0f) {
                result.status = gap < 0.0f ? SaberContactStatus::InitialOverlap
                                          : SaberContactStatus::Contact;
                return result;
            }
            // Refine actual capsule entry. Retain evaluated overlap data rather
            // than a normal at a tolerance-shell approximation of the TOI.
            float insideTime = time;
            for (uint32_t j = 0; j < SaberContactBudget::kMaxRefinements - 1; ++j) {
                const float mid = (outsideTime + insideTime) * 0.5f;
                const float midGap = distanceAt(mid);
                if (!std::isfinite(midGap)) { result.status = SaberContactStatus::InvalidInput; return result; }
                if (midGap <= 0.0f) insideTime = mid;
                else outsideTime = mid;
            }
            if (!std::isfinite(distanceAt(insideTime))) return result;
            result.status = SaberContactStatus::Contact;
            return result;
        }
        if (time == 1.0f || gap > travelBound * (1.0f - time) + tolerance) {
            result.status = SaberContactStatus::NoContact;
            return result;
        }
        outsideTime = time;
        // Never impose a minimum step: it can tunnel through a narrow contact.
        const float next = std::min(1.0f, time + 0.9f * gap / travelBound);
        if (!(next > time)) break;
        time = next;
    }
    result.status = SaberContactStatus::Unresolved;
    return result;
}

// Continuity is a caller-visible fact: unavailable motion queries only the
// current sample only; it cannot claim the newly observed blade existed earlier.
[[nodiscard]] inline SaberBoltContact querySaberBoltContact(
    const SaberImpactMotion& motion, const glm::vec3& boltStart,
    const glm::vec3& boltEnd, const SaberContactShape& shape = {}) noexcept {
    if (!motion.geometryValid) return {};
    if (!motion.available()) {
        auto contact = querySaberBoltContact(motion.current, motion.current, boltEnd, boltEnd, shape);
        contact.timeFraction = 1.0f;
        return contact;
    }
    return querySaberBoltContact(motion.previous, motion.current, boltStart, boltEnd, shape);
}

}  // namespace mdojo
