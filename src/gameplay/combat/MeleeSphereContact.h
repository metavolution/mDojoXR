#pragma once

// Earliest blade/head contact for the current spherical buzzsaw proxy.
// This is contact evidence, not a cut plane, impulse or technique verdict.
// The blade query reuses the bounded rigid capsule solver; no force is invented.
#include "gameplay/combat/SaberBoltContact.h"
#include "gameplay/combat/ProjectileTravel.h"
#include "gameplay/combat/MeleeSpherePolicy.h"

namespace mdojo {

enum class MeleeContactKind : uint8_t { None, Blade, Head, Unresolved, InvalidInput };

struct MeleeSphereContactInput {
    glm::vec3 bodyStart{0.0f}, bodyEnd{0.0f};
    glm::vec3 previousHead{0.0f}, head{0.0f};
    bool headHistoryValid = false;
    SaberImpactMotion bladeMotion{};
    bool bladeMotionProvided = false;
    SaberSegment blade{};
    bool bladeValid = false;
    SaberContactMode mode = SaberContactMode::MinimalForgiveness;
    // Body travel may end at its lunge expiry before the accepted step ends.
    // Head/grip interpolation still uses the whole-step clock.
    float beginFraction = 0.0f, endFraction = 1.0f;
};

struct MeleeSphereContact {
    MeleeContactKind kind = MeleeContactKind::None;
    float timeFraction = 1.0f;
    glm::vec3 bodyPosition{0.0f};
    glm::vec3 point{0.0f};
    SaberBoltContact blade{};
};

[[nodiscard]] inline MeleeSphereContact queryMeleeSphereContact(
    const MeleeSphereContactInput& in) noexcept {
    MeleeSphereContact out;
    if (finiteSaberVector(in.bodyEnd)) out.bodyPosition = in.bodyEnd;
    if (!finiteSaberVector(in.bodyStart) || !finiteSaberVector(in.bodyEnd) ||
        !finiteSaberVector(in.head) ||
        (in.headHistoryValid && !finiteSaberVector(in.previousHead)) ||
        !std::isfinite(in.beginFraction) || !std::isfinite(in.endFraction) ||
        in.beginFraction < 0.0f || in.endFraction > 1.0f ||
        in.endFraction <= in.beginFraction ||
        (in.mode != SaberContactMode::MinimalForgiveness &&
         in.mode != SaberContactMode::BladeOnly)) {
        out.kind = MeleeContactKind::InvalidInput;
        return out;
    }

    const float span = in.endFraction - in.beginFraction;
    ProjectileTravelHit headHit{true, false, 1.0f};
    if (in.headHistoryValid) {
        headHit = queryProjectileSphereTravel(in.bodyStart, in.bodyEnd,
            glm::mix(in.previousHead, in.head, in.beginFraction),
            glm::mix(in.previousHead, in.head, in.endFraction),
            MeleeSpherePolicy::kHeadReachRadiusM);
    } else if (in.endFraction == 1.0f) {
        // A reacquired head is an endpoint observation, not a stationary head
        // asserted over an interval for which no continuous evidence exists.
        headHit = queryProjectileSphereTravel(in.bodyEnd, in.bodyEnd,
            in.head, in.head, MeleeSpherePolicy::kHeadReachRadiusM);
        headHit.fraction = 1.0f;
    }
    if (!headHit.valid) { out.kind = MeleeContactKind::InvalidInput; return out; }

    SaberBoltContact bladeHit;
    bladeHit.status = SaberContactStatus::NoContact;
    if (in.bladeValid) {
        SaberContactShape shape;
        shape.mode = in.mode;
        shape.boltRadius = MeleeSpherePolicy::kBodyRadiusM;
        if (in.bladeMotionProvided) {
            auto motion = in.bladeMotion;
            if (!motion.geometryValid || !normalizeSaberGripPose(motion.current) ||
                (motion.available() && !normalizeSaberGripPose(motion.previous))) {
                out.kind = MeleeContactKind::InvalidInput;
                return out;
            }
            if (motion.available()) {
                auto gripAt = [&](float f) {
                    return SaberGripPose{glm::mix(motion.previous.position, motion.current.position, f),
                        glm::slerp(motion.previous.orientation, motion.current.orientation, f)};
                };
                bladeHit = querySaberBoltContact(gripAt(in.beginFraction),
                    gripAt(in.endFraction), in.bodyStart, in.bodyEnd, shape);
            } else if (in.endFraction == 1.0f) {
                bladeHit = querySaberBoltContact(motion, in.bodyEnd, in.bodyEnd, shape);
            }
        } else if (in.endFraction == 1.0f) {
            // Segment-only callers lack rigid pose history. Admit only current
            // overlap, matching anchor semantics instead of fabricating a sweep.
            const auto hit = queryProjectileCapsuleTravel(in.bodyEnd, in.bodyEnd,
                in.blade, MeleeSpherePolicy::kBodyRadiusM + saberContactRadius(in.mode));
            if (!hit.valid) { out.kind = MeleeContactKind::InvalidInput; return out; }
            if (hit.hit) {
                const glm::vec3 axis = in.blade.tip - in.blade.base;
                const float length2 = glm::dot(axis, axis);
                if (!std::isfinite(length2) || length2 <= 1.0e-12f) {
                    out.kind = MeleeContactKind::InvalidInput;
                    return out;
                }
                bladeHit.status = SaberContactStatus::InitialOverlap;
                bladeHit.timeFraction = 1.0f;
                bladeHit.projectileCenter = in.bodyEnd;
                bladeHit.bladeFraction = glm::clamp(
                    glm::dot(in.bodyEnd - in.blade.base, axis) / length2, 0.0f, 1.0f);
                bladeHit.bladeCenterlinePoint = in.blade.base + bladeHit.bladeFraction * axis;
                const glm::vec3 delta = in.bodyEnd - bladeHit.bladeCenterlinePoint;
                const float distance = glm::length(delta);
                bladeHit.normalValid = distance > 1.0e-7f;
                bladeHit.normal = bladeHit.normalValid ? delta / distance : glm::vec3(0.0f);
                bladeHit.surfacePoint = bladeHit.bladeCenterlinePoint +
                    saberContactRadius(in.mode) * bladeHit.normal;
                bladeHit.assistedContact = distance >
                    MeleeSpherePolicy::kBodyRadiusM + SaberGeometry::kCoreRadius;
            }
        }
    }
    out.blade = bladeHit;
    if (bladeHit.status == SaberContactStatus::InvalidInput ||
        bladeHit.status == SaberContactStatus::Unresolved) {
        // An unresolved blade candidate might precede a known head hit. Retire
        // safely rather than making branch order decide that missing fact.
        out.kind = bladeHit.status == SaberContactStatus::Unresolved
            ? MeleeContactKind::Unresolved : MeleeContactKind::InvalidInput;
        return out;
    }

    const bool bladeContact = bladeHit.status == SaberContactStatus::Contact ||
                              bladeHit.status == SaberContactStatus::InitialOverlap;
    const float bladeTime = in.beginFraction + span * bladeHit.timeFraction;
    const float headTime = in.beginFraction + span * headHit.fraction;
    if (bladeContact && (!headHit.hit || bladeTime <= headTime + MeleeSpherePolicy::kTieFraction)) {
        out.kind = MeleeContactKind::Blade;
        out.timeFraction = bladeTime;
        out.point = bladeHit.surfacePoint;
    } else if (headHit.hit) {
        out.kind = MeleeContactKind::Head;
        out.timeFraction = headTime;
        out.point = in.headHistoryValid ? glm::mix(in.previousHead, in.head, headTime) : in.head;
    }
    if (out.kind != MeleeContactKind::None) {
        const float localTime = (out.timeFraction - in.beginFraction) / span;
        out.bodyPosition = glm::mix(in.bodyStart, in.bodyEnd, localTime);
    }
    return out;
}

}  // namespace mdojo
