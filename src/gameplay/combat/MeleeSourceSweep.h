#pragma once

// C2b: deterministic, source-endpoint-conditioned MODEL envelope for one fixed
// saber material point expressed in buzzsaw shell/body coordinates.
//
// Assume (for the MODEL ONLY) linearly interpolated grip/body translations and
// shortest-arc SLERP of each orientation between TWO accepted source samples.
// The second-derivative envelope bounds deviation of that *interpolant* from
// its local endpoint chord; it cannot bound an unobserved real XR trajectory.
// This helper never adjudicates a cut, awards score or changes combat state.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "gameplay/SaberImpactMotion.h"
#include "gameplay/combat/MeleeSolidTrajectory.h"

namespace mdojo {

struct MeleeSourceSweepPolicy {
    // Conservative sampling/model-resolution thresholds, NOT technique grades.
    static constexpr double kMaximumSourceGapSeconds = 0.05;
    static constexpr double kMaximumChordModelDeviationM = 0.008;
    static constexpr double kPointConsistencyToleranceM = 0.00002;
    static constexpr double kMaximumCoordinateM = 10000.0;
};

enum class MeleeSourceSweepStatus : std::uint8_t {
    Invalid, SourceGap, UnderresolvedCurvature, BoundedChordModel
};

struct MeleeSourceSweep {
    MeleeSourceSweepStatus status = MeleeSourceSweepStatus::Invalid;
    double sourceDeltaSeconds = 0.0;
    double bodyLocalChordM = 0.0;
    double gripAngleRad = 0.0, bodyAngleRad = 0.0;
    // Upper bound on the chord discrepancy and arc length ONLY under the
    // explicit translation/SLERP interpolation assumptions above.
    double modeledChordDeviationUpperM = 0.0;
    double modeledPathLengthUpperM = 0.0;
    // Path-length upper bound divided by source time: upper bound on the
    // MODEL's interval-AVERAGE speed, not an instantaneous velocity bound.
    double modeledAverageSpeedUpperMps = 0.0;
    // When an arena trajectory is supplied, count and bound the known phase
    // knots as well as the per-segment translation/SLERP curvature.
    std::uint8_t modeledPhaseSegments = 0;
    double maximumKnownPhaseKinkM = 0.0;

    [[nodiscard]] bool boundedModel() const noexcept {
        return status == MeleeSourceSweepStatus::BoundedChordModel;
    }
};

[[nodiscard]] inline double meleeSourceShortestArc(glm::dquat a,
                                                     glm::dquat b) noexcept {
    // Both quaternions must already be finite and normalized.
    const double alignment = std::clamp(std::abs(glm::dot(a, b)), 0.0, 1.0);
    return 2.0 * std::acos(alignment);
}

[[nodiscard]] inline MeleeSourceSweep queryMeleeSourceSweep(
    SaberGripPose fromGrip, SaberGripPose toGrip,
    MeleeSolidPose fromBody, MeleeSolidPose toBody,
    double seconds, double bladeFraction,
    const glm::dvec3& fromPointLocal,
    const glm::dvec3& toPointLocal) noexcept {
    MeleeSourceSweep out;
    if (!std::isfinite(seconds) || seconds <= 0.0 ||
        !std::isfinite(bladeFraction) || bladeFraction < 0.0 || bladeFraction > 1.0 ||
        !normalizeSaberGripPose(fromGrip) || !normalizeSaberGripPose(toGrip) ||
        !normalizeMeleeSolidPose(fromBody) || !normalizeMeleeSolidPose(toBody) ||
        !finiteMeleeVector(fromPointLocal) || !finiteMeleeVector(toPointLocal)) return out;
    const glm::dvec3 gf(fromGrip.position), gt(toGrip.position);
    if (glm::length(gf) > MeleeSourceSweepPolicy::kMaximumCoordinateM ||
        glm::length(gt) > MeleeSourceSweepPolicy::kMaximumCoordinateM ||
        glm::length(fromBody.position) > MeleeSourceSweepPolicy::kMaximumCoordinateM ||
        glm::length(toBody.position) > MeleeSourceSweepPolicy::kMaximumCoordinateM) return out;

    const glm::dquat qf(double(fromGrip.orientation.w),
        double(fromGrip.orientation.x), double(fromGrip.orientation.y),
        double(fromGrip.orientation.z));
    const glm::dquat qt(double(toGrip.orientation.w),
        double(toGrip.orientation.x), double(toGrip.orientation.y),
        double(toGrip.orientation.z));
    const double radius = double(SaberGeometry::kEmitterOffsetFromGrip) +
        bladeFraction * double(SaberGeometry::kBladeLength);
    const auto modelPoint = [radius](glm::dquat gripOrientation,
        const glm::dvec3& gripPosition, const MeleeSolidPose& body) noexcept {
        const auto world = gripPosition +
            gripOrientation * glm::dvec3(0.0, 0.0, -radius);
        return glm::conjugate(body.orientation) * (world - body.position);
    };
    if (glm::length(modelPoint(qf, gf, fromBody) - fromPointLocal) >
            MeleeSourceSweepPolicy::kPointConsistencyToleranceM ||
        glm::length(modelPoint(qt, gt, toBody) - toPointLocal) >
            MeleeSourceSweepPolicy::kPointConsistencyToleranceM) return out;

    const auto p0 = gf - fromBody.position;
    const auto p1 = gt - toBody.position;
    const double relativeTranslation = glm::length(p1 - p0);
    const double maxRelativePosition = std::max(glm::length(p0), glm::length(p1));
    const double gripArc = meleeSourceShortestArc(qf, qt);
    const double bodyArc = meleeSourceShortestArc(fromBody.orientation, toBody.orientation);
    const double chord = glm::length(toPointLocal - fromPointLocal);
    // With normalized time u in [0,1], y(u) = linearly interpolated relative
    // translation + R_grip(u)*r and x(u)=R_body(u)^-1*y(u).
    // ||x''|| <= r*g^2 + 2*b*(|dT| + r*g) + b^2*(max|T| + r).
    // Therefore ||x(u) - lerp(x(0),x(1),u)|| <= sup||x''||/8.
    // This is a mathematical bound for the declared interpolation, not a
    // physical bound for unobserved headset/body motion between samples.
    const double curvature = radius * gripArc * gripArc +
        2.0 * bodyArc * (relativeTranslation + radius * gripArc) +
        bodyArc * bodyArc * (maxRelativePosition + radius);
    const double lengthUpper = relativeTranslation + radius * gripArc +
        bodyArc * (maxRelativePosition + radius);
    const double deviation = curvature / 8.0;
    if (!std::isfinite(curvature) || !std::isfinite(lengthUpper) ||
        !std::isfinite(chord) || !std::isfinite(deviation) ||
        chord > lengthUpper + MeleeSourceSweepPolicy::kPointConsistencyToleranceM) return out;
    out.sourceDeltaSeconds = seconds;
    out.bodyLocalChordM = chord;
    out.gripAngleRad = gripArc;
    out.bodyAngleRad = bodyArc;
    out.modeledChordDeviationUpperM = deviation;
    out.modeledPathLengthUpperM = lengthUpper;
    out.modeledAverageSpeedUpperMps = lengthUpper / seconds;
    if (!std::isfinite(out.modeledAverageSpeedUpperMps)) return {};
    out.status = seconds > MeleeSourceSweepPolicy::kMaximumSourceGapSeconds
        ? MeleeSourceSweepStatus::SourceGap
        : deviation > MeleeSourceSweepPolicy::kMaximumChordModelDeviationM
            ? MeleeSourceSweepStatus::UnderresolvedCurvature
            : MeleeSourceSweepStatus::BoundedChordModel;
    return out;
}

// Explicit source-interval grip interpolation used by the piecewise model.
// It is never substituted for a canonical source endpoint.
[[nodiscard]] inline SaberGripPose interpolateMeleeSourceGrip(
    SaberGripPose from, SaberGripPose to, double fraction) noexcept {
    const float t = static_cast<float>(std::clamp(fraction, 0.0, 1.0));
    if (glm::dot(from.orientation, to.orientation) < 0.0f)
        to.orientation = -to.orientation;
    SaberGripPose out;
    out.position = glm::mix(from.position, to.position, t);
    out.orientation = glm::normalize(glm::slerp(from.orientation, to.orientation, t));
    return out;
}

// The arena already owns the exact actor's finite PHASE trajectory, including
// dash-stop and recover knots. A single source-endpoint chord cannot bound
// this known piecewise path. For each affine/SLERP subspan, bound curvature
// relative to its own chord; then add the largest phase-knot deviation from
// the full-interval chord. This provides a conservative upper bound on the
// DECLARED PIECEWISE INTERPOLANT, not the unknown between-sample reality.
[[nodiscard]] inline MeleeSourceSweep queryMeleePhaseSourceSweep(
    SaberGripPose fromGrip, SaberGripPose toGrip,
    MeleeSolidPose fromBody, MeleeSolidPose toBody,
    double sourceSeconds, double bladeFraction,
    const glm::dvec3& fromPointLocal,
    const glm::dvec3& toPointLocal,
    const MeleeSolidTrajectory& phases) noexcept {
    const auto endpoint = queryMeleeSourceSweep(fromGrip, toGrip,
        fromBody, toBody, sourceSeconds, bladeFraction,
        fromPointLocal, toPointLocal);
    if (endpoint.status == MeleeSourceSweepStatus::Invalid ||
        !phases.complete() || phases.count > MeleeSolidTrajectory::kMaxSegments ||
        !normalizeSaberGripPose(fromGrip) || !normalizeSaberGripPose(toGrip) ||
        !normalizeMeleeSolidPose(fromBody) || !normalizeMeleeSolidPose(toBody) ||
        glm::length(phases.segments[0].previous.position - fromBody.position) > 1.0e-5 ||
        glm::length(phases.segments[phases.count - 1].current.position - toBody.position) > 1.0e-5)
        return {};
    const auto orientedLike = [](MeleeSolidPose a, MeleeSolidPose b) noexcept {
        if (!normalizeMeleeSolidPose(a) || !normalizeMeleeSolidPose(b)) return false;
        return std::abs(glm::dot(a.orientation, b.orientation)) > 1.0 - 1.0e-6;
    };
    if (!orientedLike(phases.segments[0].previous, fromBody) ||
        !orientedLike(phases.segments[phases.count - 1].current, toBody)) return {};

    MeleeSourceSweep out = endpoint;
    double modeledArcUpper = 0.0;
    double withinSegmentDeviation = 0.0;
    double maxKnotDeviation = 0.0;
    const auto globalChord = toPointLocal - fromPointLocal;
    for (std::size_t i = 0; i < phases.count; ++i) {
        const auto& phase = phases.segments[i];
        // A broken rigid predecessor must not qualify a swept source model.
        if (!phase.continuous) return {};
        const double durationFraction = phase.endFraction - phase.beginFraction;
        if (durationFraction <= 0.0 || !std::isfinite(durationFraction)) return {};
        const auto beginGrip = interpolateMeleeSourceGrip(
            fromGrip, toGrip, phase.beginFraction);
        const auto endGrip = interpolateMeleeSourceGrip(
            fromGrip, toGrip, phase.endFraction);
        const auto localPoint = [bladeFraction](SaberGripPose grip,
                                                MeleeSolidPose body) noexcept {
            if (!normalizeSaberGripPose(grip) || !normalizeMeleeSolidPose(body))
                return glm::dvec3(std::numeric_limits<double>::quiet_NaN());
            const glm::dquat rotation(double(grip.orientation.w),
                double(grip.orientation.x), double(grip.orientation.y),
                double(grip.orientation.z));
            const double reach = double(SaberGeometry::kEmitterOffsetFromGrip) +
                bladeFraction * double(SaberGeometry::kBladeLength);
            const auto world = glm::dvec3(grip.position) +
                rotation * glm::dvec3(0.0, 0.0, -reach);
            return glm::conjugate(body.orientation) * (world - body.position);
        };
        const auto fromLocal = localPoint(beginGrip, phase.previous);
        const auto toLocal = localPoint(endGrip, phase.current);
        if (!finiteMeleeVector(fromLocal) || !finiteMeleeVector(toLocal)) return {};
        const auto segment = queryMeleeSourceSweep(beginGrip, endGrip,
            phase.previous, phase.current, durationFraction * sourceSeconds,
            bladeFraction, fromLocal, toLocal);
        if (segment.status == MeleeSourceSweepStatus::Invalid) return {};
        modeledArcUpper += segment.modeledPathLengthUpperM;
        withinSegmentDeviation = std::max(withinSegmentDeviation,
            segment.modeledChordDeviationUpperM);
        maxKnotDeviation = std::max(maxKnotDeviation,
            glm::length(fromLocal - (fromPointLocal + phase.beginFraction * globalChord)));
        maxKnotDeviation = std::max(maxKnotDeviation,
            glm::length(toLocal - (fromPointLocal + phase.endFraction * globalChord)));
    }
    // Explicit small numerical allowance for float-valued grip interpolation.
    constexpr double numericSlackM = 0.00005;
    out.modeledChordDeviationUpperM = maxKnotDeviation +
        withinSegmentDeviation + numericSlackM;
    out.maximumKnownPhaseKinkM = maxKnotDeviation;
    out.modeledPathLengthUpperM = modeledArcUpper;
    out.modeledAverageSpeedUpperMps = modeledArcUpper / sourceSeconds;
    out.modeledPhaseSegments = phases.count;
    if (!std::isfinite(out.modeledChordDeviationUpperM) ||
        !std::isfinite(modeledArcUpper) ||
        !std::isfinite(out.modeledAverageSpeedUpperMps) ||
        out.bodyLocalChordM > modeledArcUpper + numericSlackM) return {};
    out.status = sourceSeconds > MeleeSourceSweepPolicy::kMaximumSourceGapSeconds
        ? MeleeSourceSweepStatus::SourceGap
        : out.modeledChordDeviationUpperM >
            MeleeSourceSweepPolicy::kMaximumChordModelDeviationM
            ? MeleeSourceSweepStatus::UnderresolvedCurvature
            : MeleeSourceSweepStatus::BoundedChordModel;
    return out;
}

struct MeleeSourceSweepSummary {
    std::uint8_t sourceIntervals = 0;
    std::uint8_t boundedModelIntervals = 0;
    std::uint8_t underresolvedIntervals = 0;
    double maximumSourceGapSeconds = 0.0;
    double maximumModeledDeviationM = 0.0;
    double maximumModeledAverageSpeedUpperMps = 0.0;
    double maximumKnownPhaseKinkM = 0.0;
    std::uint8_t maximumPhaseSegments = 0;
    MeleeSourceSweepStatus lastStatus = MeleeSourceSweepStatus::Invalid;

    void append(const MeleeSourceSweep& result) noexcept {
        // Owned by a 32-sample trace. Saturation protects reuse elsewhere.
        if (sourceIntervals != std::numeric_limits<std::uint8_t>::max()) ++sourceIntervals;
        if (result.boundedModel()) {
            if (boundedModelIntervals != std::numeric_limits<std::uint8_t>::max())
                ++boundedModelIntervals;
        } else if (underresolvedIntervals != std::numeric_limits<std::uint8_t>::max()) {
            ++underresolvedIntervals;
        }
        lastStatus = result.status;
        maximumSourceGapSeconds = std::max(maximumSourceGapSeconds,
                                            result.sourceDeltaSeconds);
        maximumModeledDeviationM = std::max(maximumModeledDeviationM,
                                            result.modeledChordDeviationUpperM);
        maximumModeledAverageSpeedUpperMps = std::max(maximumModeledAverageSpeedUpperMps,
                                               result.modeledAverageSpeedUpperMps);
        maximumKnownPhaseKinkM = std::max(maximumKnownPhaseKinkM,
                                           result.maximumKnownPhaseKinkM);
        maximumPhaseSegments = std::max(maximumPhaseSegments,
                                         result.modeledPhaseSegments);
    }

    [[nodiscard]] bool whollyBounded() const noexcept {
        return sourceIntervals >= 2 && underresolvedIntervals == 0 &&
               boundedModelIntervals == sourceIntervals;
    }
};

} // namespace mdojo
