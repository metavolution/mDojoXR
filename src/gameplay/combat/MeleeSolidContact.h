#pragma once

// Bounded continuous candidates against declared solids. A candidate is not
// traversal, severance, a score or a technique grade. No arena/renderer owner.
#include "gameplay/SaberImpactMotion.h"
#include "gameplay/combat/MeleeSolidDistance.h"

namespace mdojo {

enum class MeleeSolidContactStatus : std::uint8_t {
    NoContact, Contact, InitialOverlap, EndpointOverlap,
    Unavailable, Unresolved, InvalidInput
};

struct MeleeSolidContactBudget {
    static constexpr std::uint32_t kMaxEvaluations = 256;
    static constexpr std::uint32_t kMaxDepth = 24;
    static constexpr double kTimeBracketFraction = 1.0e-6;
    // Separation proofs allow arithmetic error; overlap still requires d<=r.
    // This is not hitbox inflation. Reject out-of-domain coordinates explicitly.
    static constexpr double kSeparationErrorM = 1.0e-9;
    static constexpr double kMaxCoordinateMagnitudeM = 10000.0;
};

struct MeleeSolidMotion {
    MeleeSolidPose previous{}, current{};
    bool continuous = false;
    // Body poses bound this phase segment; probe poses describe the whole
    // accepted interval. Result times use this same whole-interval clock.
    double beginFraction = 0.0, endFraction = 1.0;
    // Exact constant angular acceleration over this phase segment, expressed
    // as 0.5 * acceleration(rad/s^2) * duration(s)^2. The end angle remains
    // authoritative; x*(x-1) restores the nonlinear path between endpoints.
    double rotorAccelerationTerm = 0.0;
};

struct MeleeSolidContact {
    MeleeSolidContactStatus status = MeleeSolidContactStatus::InvalidInput;
    double timeLower = 0.0, timeUpper = 1.0;
    MeleeSolidDistance witness{}; // part identity, centerline/material points
    MeleeSolidPose bodyAtContact{};
    std::uint32_t distanceEvaluations = 0;
    bool continuous = false;
    bool physicalCoreOverlap = false; // blade only, observed d<=core radius
    bool assistedContact = false;     // blade only, not evidence of core traversal

    [[nodiscard]] bool contact() const noexcept {
        return status == MeleeSolidContactStatus::Contact ||
               status == MeleeSolidContactStatus::InitialOverlap ||
               status == MeleeSolidContactStatus::EndpointOverlap;
    }
};

namespace melee_contact_detail {

[[nodiscard]] inline bool coordinateAdmitted(const glm::dvec3& v) noexcept {
    return finiteMeleeVector(v) &&
        std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)}) <=
        MeleeSolidContactBudget::kMaxCoordinateMagnitudeM;
}

[[nodiscard]] inline double angularTravel(glm::dquat a, glm::dquat b) noexcept {
    if (glm::dot(a, b) < 0) b = -b;
    const auto delta = b * glm::conjugate(a);
    return 2 * std::atan2(glm::length(glm::dvec3(delta.x, delta.y, delta.z)),
                         std::max(0.0, delta.w));
}

[[nodiscard]] inline MeleeSolidPose bodyAt(const MeleeSolidMotion& body,
                                          double localTime) noexcept {
    return {glm::mix(body.previous.position, body.current.position, localTime),
        glm::normalize(glm::slerp(body.previous.orientation, body.current.orientation, localTime)),
        body.previous.rotorAngle + localTime * (body.current.rotorAngle - body.previous.rotorAngle) +
        body.rotorAccelerationTerm * localTime * (localTime - 1.0)};
}

[[nodiscard]] inline bool admitBody(MeleeSolidMotion& body) noexcept {
    if (!std::isfinite(body.beginFraction) || !std::isfinite(body.endFraction) ||
        body.beginFraction < 0 || body.endFraction > 1 || body.endFraction <= body.beginFraction ||
        !std::isfinite(body.rotorAccelerationTerm) ||
        !normalizeMeleeSolidPose(body.current) || !coordinateAdmitted(body.current.position))
        return false;
    if (!body.continuous) {
        body.previous = body.current;
        body.rotorAccelerationTerm = 0.0; // no sweep across a source break
        return true;
    }
    if (!normalizeMeleeSolidPose(body.previous) || !coordinateAdmitted(body.previous.position))
        return false;
    if (glm::dot(body.previous.orientation, body.current.orientation) < 0)
        body.current.orientation = -body.current.orientation;
    return true;
}

template<class SegmentAt>
[[nodiscard]] inline MeleeSolidContact sweep(const MeleeSolidMotion& body,
    SegmentAt segmentAt, double probeTravel, double radius, double coreRadius,
    bool blade, bool continuous, std::uint8_t parts, std::uint32_t evaluationLimit) noexcept {
    MeleeSolidContact out;
    out.continuous = continuous;
    if (parts == 0 || (parts & ~MeleeSolidGeometry::kAllParts) != 0 ||
        !std::isfinite(radius) || radius < 0 || !std::isfinite(probeTravel) ||
        evaluationLimit == 0 || evaluationLimit > MeleeSolidContactBudget::kMaxEvaluations) return out;

    const double radiusBound = MeleeSolidGeometry::kBoundingRadiusM;
    // A material point moves by translation + angular travel * maximum reach.
    // Endpoint displacement alone misses both blade arcs and full rotor turns.
    const double travelBound = (probeTravel + glm::length(body.current.position - body.previous.position) +
        radiusBound * (angularTravel(body.previous.orientation, body.current.orientation) +
                       std::abs(body.current.rotorAngle - body.previous.rotorAngle))) *
        (1.0 + 64 * std::numeric_limits<double>::epsilon());
    if (!std::isfinite(travelBound)) return out;
    auto evaluate = [&](double localTime) {
        ++out.distanceEvaluations;
        const auto segment = segmentAt(localTime);
        return queryMeleeSolidDistance(segment[0], segment[1], bodyAt(body, localTime), parts);
    };
    auto commit = [&](double lower, double upper, const MeleeSolidDistance& witness,
                      MeleeSolidContactStatus status) {
        const double span = body.endFraction - body.beginFraction;
        out.timeLower = body.beginFraction + lower * span;
        out.timeUpper = body.beginFraction + upper * span;
        out.witness = witness;
        out.bodyAtContact = bodyAt(body, upper);
        out.status = status;
        out.physicalCoreOverlap = blade && witness.distance <= coreRadius;
        out.assistedContact = blade && !out.physicalCoreOverlap;
    };
    if (!continuous) {
        // A partial phase segment has no current endpoint observation of the
        // reacquired probe. Unavailable is distinct from a certified miss.
        if (body.endFraction != 1.0) {
            out.status = MeleeSolidContactStatus::Unavailable;
            return out;
        }
        const auto end = evaluate(1);
        if (!end.valid) return out;
        if (end.distance <= radius) commit(1, 1, end, MeleeSolidContactStatus::EndpointOverlap);
        else out.status = MeleeSolidContactStatus::Unavailable;
        // A separated endpoint after a source/pose break cannot certify the
        // preceding swept interval as a miss. This matters when an exact
        // actor owns damage, rather than merely publishing a preview.
        return out;
    }

    const auto start = evaluate(0);
    if (!start.valid) return out;
    if (start.distance <= radius) {
        commit(0, 0, start, MeleeSolidContactStatus::InitialOverlap);
        return out;
    }
    if (evaluationLimit == 1) {
        out.status = MeleeSolidContactStatus::Unresolved;
        return out;
    }
    const auto end = evaluate(1);
    if (!end.valid) return out;
    struct Interval { double begin, end, beginGap, endGap; std::uint32_t depth; };
    // Depth-first chronological traversal keeps at most one right sibling per
    // depth. Every rejected interval is separated by a Lipschitz proof.
    std::array<Interval, MeleeSolidContactBudget::kMaxDepth + 1> stack{};
    std::size_t count = 1;
    stack[0] = {0, 1, start.distance - radius, end.distance - radius, 0};
    double uncertainBegin = -1.0;
    const double span = body.endFraction - body.beginFraction;
    while (count != 0) {
        const auto interval = stack[--count];
        const double width = interval.end - interval.begin;
        if (uncertainBegin >= 0 && (interval.begin - uncertainBegin) * span >
            MeleeSolidContactBudget::kTimeBracketFraction) {
            out.status = MeleeSolidContactStatus::Unresolved;
            out.timeLower = body.beginFraction + uncertainBegin * span;
            out.timeUpper = body.beginFraction + interval.begin * span;
            return out;
        }
        // For any time t: gap(a)<=gap(t)+L*(t-a), likewise at b.
        // Adding gives gap(t)>=(gap(a)+gap(b)-L*(b-a))/2.
        const double lowerBound = (interval.beginGap + interval.endGap - travelBound * width) * 0.5;
        if (lowerBound > MeleeSolidContactBudget::kSeparationErrorM) continue;
        const double lower = uncertainBegin >= 0 ? uncertainBegin : interval.begin;
        out.timeLower = body.beginFraction + lower * span;
        out.timeUpper = body.beginFraction + interval.end * span;
        if ((interval.end - lower) * span <= MeleeSolidContactBudget::kTimeBracketFraction) {
            if (interval.endGap <= 0 &&
                out.distanceEvaluations < evaluationLimit) {
                const auto witness = evaluate(interval.end);
                if (!witness.valid) return out;
                // Actual overlap is mandatory; tolerance only bounds time.
                if (witness.distance <= radius) {
                    commit(lower, interval.end, witness, MeleeSolidContactStatus::Contact);
                    return out;
                }
            }
        }
        if (width * span <= MeleeSolidContactBudget::kTimeBracketFraction / 16) {
            // A conservative bound can leave a tiny separated cell undecided
            // just before entry. Retain it, and admit a later observed overlap
            // only inside the SAME bounded time bracket. A tangent or an earlier
            // ambiguous interval never gets skipped in favor of a distant hit.
            if (uncertainBegin < 0) uncertainBegin = interval.begin;
            continue;
        }
        if (interval.depth == MeleeSolidContactBudget::kMaxDepth ||
            out.distanceEvaluations >= evaluationLimit - 1) {
            out.status = MeleeSolidContactStatus::Unresolved;
            return out;
        }
        const double mid = (interval.begin + interval.end) * 0.5;
        const auto witness = evaluate(mid);
        if (!witness.valid) return out;
        const double gap = witness.distance - radius;
        // Push later first, so an unresolved earlier candidate blocks a later
        // observed overlap. No branch-order claim of precise first contact.
        stack[count++] = {mid, interval.end, gap, interval.endGap, interval.depth + 1};
        stack[count++] = {interval.begin, mid, interval.beginGap, gap, interval.depth + 1};
    }
    out.status = uncertainBegin < 0 ? MeleeSolidContactStatus::NoContact
                                   : MeleeSolidContactStatus::Unresolved;
    if (uncertainBegin < 0) out.timeLower = out.timeUpper = body.endFraction;
    else out.timeLower = body.beginFraction + uncertainBegin * span;
    return out;
}

} // namespace melee_contact_detail

[[nodiscard]] inline MeleeSolidContact queryMeleeBladeSolidContact(
    MeleeSolidMotion body, SaberImpactMotion motion,
    SaberContactMode mode = SaberContactMode::MinimalForgiveness,
    std::uint8_t parts = MeleeSolidGeometry::kAllParts,
    std::uint32_t evaluationLimit = MeleeSolidContactBudget::kMaxEvaluations) noexcept {
    using namespace melee_contact_detail;
    if ((mode != SaberContactMode::MinimalForgiveness && mode != SaberContactMode::BladeOnly) ||
        !admitBody(body) || !motion.geometryValid || !normalizeSaberGripPose(motion.current) ||
        !coordinateAdmitted(glm::dvec3(motion.current.position))) return {};
    const bool continuous = body.continuous && motion.available();
    if (motion.available() && (!normalizeSaberGripPose(motion.previous) ||
        !coordinateAdmitted(glm::dvec3(motion.previous.position)))) return {};
    if (!continuous) motion.previous = motion.current;
    auto previous = glm::normalize(glm::dquat(motion.previous.orientation));
    auto current = glm::normalize(glm::dquat(motion.current.orientation));
    if (glm::dot(previous, current) < 0) current = -current;
    const double begin = continuous ? body.beginFraction : 1.0;
    const double end = continuous ? body.endFraction : 1.0;
    const auto startQ = glm::normalize(glm::slerp(previous, current, begin));
    const auto endQ = glm::normalize(glm::slerp(previous, current, end));
    const auto startP = glm::mix(glm::dvec3(motion.previous.position), glm::dvec3(motion.current.position), begin);
    const auto endP = glm::mix(glm::dvec3(motion.previous.position), glm::dvec3(motion.current.position), end);
    const double reach = double(SaberGeometry::kEmitterOffsetFromGrip) +
                         double(SaberGeometry::kBladeLength);
    const double travel = glm::length(endP - startP) + angularTravel(startQ, endQ) * reach;
    auto segmentAt = [&](double fraction) {
        const auto q = glm::normalize(glm::slerp(startQ, endQ, fraction));
        const auto forward = q * glm::dvec3(0, 0, -1);
        const auto base = glm::mix(startP, endP, fraction) +
                          forward * double(SaberGeometry::kEmitterOffsetFromGrip);
        return std::array<glm::dvec3, 2>{base, base + forward * double(SaberGeometry::kBladeLength)};
    };
    return sweep(body, segmentAt, travel, saberContactRadius(mode), SaberGeometry::kCoreRadius,
                 true, continuous, parts, evaluationLimit);
}

// Radius is an explicitly supplied head/armor probe policy, not anatomy inferred
// from the headset or the old sphere body's combined gameplay reach.
[[nodiscard]] inline MeleeSolidContact queryMeleeSphereSolidContact(
    MeleeSolidMotion body, glm::dvec3 previous, const glm::dvec3& current,
    double radius, bool probeHistoryValid,
    std::uint8_t parts = MeleeSolidGeometry::kAllParts,
    std::uint32_t evaluationLimit = MeleeSolidContactBudget::kMaxEvaluations) noexcept {
    using namespace melee_contact_detail;
    if (!admitBody(body) || !coordinateAdmitted(current) ||
        (probeHistoryValid && !coordinateAdmitted(previous))) return {};
    const bool continuous = body.continuous && probeHistoryValid;
    if (!continuous) previous = current;
    const auto start = glm::mix(previous, current, continuous ? body.beginFraction : 1.0);
    const auto end = glm::mix(previous, current, continuous ? body.endFraction : 1.0);
    auto segmentAt = [&](double fraction) {
        const auto point = glm::mix(start, end, fraction);
        return std::array<glm::dvec3, 2>{point, point};
    };
    return sweep(body, segmentAt, glm::length(end - start), radius, radius,
                 false, continuous, parts, evaluationLimit);
}

} // namespace mdojo
