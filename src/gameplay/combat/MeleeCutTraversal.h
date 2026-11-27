#pragma once

// C1a: bounded, non-scoring physical-core traversal evidence for the immutable
// buzzsaw SHELL. This never awards a cut, selects a plane or creates fragments.
// The exact contact authority owns the attack outcome; this value only retains
// admitted post-contact shell-interior observations in body-local coordinates.
// Knives/assisted capsule overlap are not shell penetration evidence.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "gameplay/SaberImpactMotion.h"
#include "gameplay/combat/MeleeSolidDistance.h"
#include "gameplay/combat/MeleeShellCrossing.h"
#include "gameplay/combat/MeleeCutPlane.h"
#include "gameplay/combat/MeleeSourcePlaneStability.h"

namespace mdojo {

enum class MeleeShellSectionKind : std::uint8_t {
    Invalid, Separated, Tangent, Interior
};

struct MeleeShellSection {
    MeleeShellSectionKind kind = MeleeShellSectionKind::Invalid;
    glm::dvec3 bladeStartLocal{0.0}, bladeEndLocal{0.0};
    glm::dvec3 entryLocal{0.0}, exitLocal{0.0};
    double bladeEnterFraction = 0.0, bladeExitFraction = 0.0;
    double interiorLengthM = 0.0, interiorDepthM = 0.0;
};

// Positive inside a closed convex polyhedron, in metres. The face convention
// is the same outward-CCW immutable shell used by MeleeSolidDistance and draw.
// Segment clipping is an instantaneous geometric observation, NOT a swept
// collision or proof that a rapidly moving blade did not skip the volume.
[[nodiscard]] inline MeleeShellSection queryMeleeShellSection(
    SaberGripPose grip, MeleeSolidPose shell) noexcept {
    MeleeShellSection out;
    if (!normalizeSaberGripPose(grip) || !normalizeMeleeSolidPose(shell) ||
        !finiteMeleeVector(shell.position) ||
        glm::length(shell.position) > 10000.0 ||
        glm::length(glm::dvec3(grip.position)) > 10000.0) return out;
    const glm::dquat hand{double(grip.orientation.w), double(grip.orientation.x),
                          double(grip.orientation.y), double(grip.orientation.z)};
    const glm::dvec3 forward = hand * glm::dvec3(0.0, 0.0, -1.0);
    const glm::dvec3 base = glm::dvec3(grip.position) +
        forward * double(SaberGeometry::kEmitterOffsetFromGrip);
    const glm::dvec3 tip = base + forward * double(SaberGeometry::kBladeLength);
    const auto inverse = glm::conjugate(shell.orientation);
    out.bladeStartLocal = inverse * (base - shell.position);
    out.bladeEndLocal = inverse * (tip - shell.position);
    if (!finiteMeleeVector(out.bladeStartLocal) ||
        !finiteMeleeVector(out.bladeEndLocal)) return {};

    const glm::dvec3 delta = out.bladeEndLocal - out.bladeStartLocal;
    double enter = 0.0, leave = 1.0;
    for (const auto& face : kMeleeShellSolid.faces) {
        const auto a = kMeleeShellSolid.vertices[face[0]];
        const auto normal = glm::cross(kMeleeShellSolid.vertices[face[1]] - a,
                                       kMeleeShellSolid.vertices[face[2]] - a);
        const double length = glm::length(normal);
        if (!std::isfinite(length) || length < 1.0e-14) return {};
        const double start = glm::dot(normal, out.bladeStartLocal - a);
        const double slope = glm::dot(normal, delta);
        const double eps = 1.0e-12 * length;
        if (std::abs(slope) <= eps) {
            if (start > eps) { out.kind = MeleeShellSectionKind::Separated; return out; }
            continue;
        }
        const double crossing = -start / slope;
        if (!std::isfinite(crossing)) return {};
        if (slope < 0.0) enter = std::max(enter, crossing);
        else leave = std::min(leave, crossing);
        if (enter > leave + 1.0e-12) {
            out.kind = MeleeShellSectionKind::Separated;
            return out;
        }
    }
    if (leave < 0.0 || enter > 1.0) {
        out.kind = MeleeShellSectionKind::Separated;
        return out;
    }
    out.bladeEnterFraction = std::clamp(enter, 0.0, 1.0);
    out.bladeExitFraction = std::clamp(leave, 0.0, 1.0);
    out.entryLocal = out.bladeStartLocal + out.bladeEnterFraction * delta;
    out.exitLocal = out.bladeStartLocal + out.bladeExitFraction * delta;
    out.interiorLengthM = glm::length(out.exitLocal - out.entryLocal);
    const auto midpoint = (out.entryLocal + out.exitLocal) * 0.5;
    double depth = std::numeric_limits<double>::infinity();
    for (const auto& face : kMeleeShellSolid.faces) {
        const auto a = kMeleeShellSolid.vertices[face[0]];
        const auto n = glm::cross(kMeleeShellSolid.vertices[face[1]] - a,
                                  kMeleeShellSolid.vertices[face[2]] - a);
        depth = std::min(depth, -glm::dot(n, midpoint - a) / glm::length(n));
    }
    if (!std::isfinite(out.interiorLengthM) || !std::isfinite(depth)) return {};
    out.interiorDepthM = std::max(0.0, depth);
    out.kind = out.interiorLengthM > 1.0e-5 && out.interiorDepthM > 1.0e-5
        ? MeleeShellSectionKind::Interior : MeleeShellSectionKind::Tangent;
    return out;
}

[[nodiscard]] inline SaberGripPose interpolateMeleeCutGrip(
    const SaberImpactMotion& motion, double fraction) noexcept {
    const float t = static_cast<float>(std::clamp(fraction, 0.0, 1.0));
    SaberGripPose result;
    result.position = glm::mix(motion.previous.position, motion.current.position, t);
    glm::quat previous = motion.previous.orientation;
    glm::quat current = motion.current.orientation;
    if (glm::dot(previous, current) < 0.0f) current = -current;
    result.orientation = glm::normalize(glm::slerp(previous, current, t));
    return result;
}

enum class MeleeCutTraceKind : std::uint8_t {
    None, Candidate, ModelInteriorCandidate, InteriorWitness,
    SeparatedAfterInterior, ModelTwoSidedCandidate, SameSideWithdrawal,
    ExpiredUngraded, ContinuityLost, CapacityExceeded
};

struct MeleeCutSample {
    double secondsSinceContact = 0.0; // source pose clock, not display time
    glm::dvec3 bladePointLocal{0.0}; // fixed blade-fraction material sample
    MeleeShellSectionKind section = MeleeShellSectionKind::Invalid;
    MeleeShellPointRegion pointRegion = MeleeShellPointRegion::Invalid;
    // Distinguish accepted source endpoints from contact-model interpolation.
    // An interpolated intersection is NEVER an observed interior witness.
    bool sourceEndpoint = false;
    double interiorLengthM = 0.0, interiorDepthM = 0.0;
};

struct MeleeCutTrace {
    static constexpr std::size_t kMaxSamples = 32;
    static constexpr double kMaxSourceSeconds = 0.18;
    std::array<MeleeCutSample, kMaxSamples> samples{};
    std::uint8_t count = 0;
    MeleeCutTraceKind kind = MeleeCutTraceKind::None;
    std::uint64_t actorLifetime = 0, attackId = 0;
    double bladeFraction = 0.0; // fixed physical blade coordinate at first contact
    double observedSourceSeconds = 0.0;
    double bodyLocalPointTravelM = 0.0; // includes model-only sample spacing
    double admittedEndpointChordTravelM = 0.0; // distinct source endpoints only
    double maxInteriorLengthM = 0.0, maxInteriorDepthM = 0.0;
    double maxEndpointInteriorDepthM = 0.0;
    // C1b: only the *same fixed blade material point*, not an arbitrary part
    // of the blade section, can witness entry, interior and subsequent exit.
    bool sawInterior = false; // only accepted source endpoints count
    bool hasSourcePredecessor = false;
    glm::dvec3 lastSourcePointLocal{0.0};
    MeleeShellPointRegion lastSourceRegion = MeleeShellPointRegion::Invalid;
    double lastSourceSeconds = 0.0;
    MeleeShellFaceWitness modeledEntry{}, modeledExit{};
    MeleeShellExitTopology exitTopology = MeleeShellExitTopology::Unresolved;
    // C2a stays a *proposal*, not a simulation outcome or fragment plane.
    bool haveAdmittedInteriorAxis = false;
    glm::dvec3 admittedInteriorAxisLocal{0.0};
    glm::dvec3 admittedInteriorPointLocal{0.0};
    MeleeCutPlaneProposal planeProposal{};
    // C2b qualifies ONLY a declared linear-translation/SLERP chord MODEL.
    // These fields cannot be interpreted as observed between-frame movement.
    MeleeSourceSweepSummary sourceSweep{};
    MeleeSourcePlaneStability planeStability{};
    SaberGripPose lastSourceGrip{};
    MeleeSolidPose lastSourceBody{};
    glm::dvec3 lastSourceBladeAxisLocal{0.0};
    SaberMotionTimeBasis timeBasis = SaberMotionTimeBasis::Unavailable;
    MeleeSolidPose lastBodyPose{};

    [[nodiscard]] bool active() const noexcept {
        return kind == MeleeCutTraceKind::Candidate ||
               kind == MeleeCutTraceKind::ModelInteriorCandidate ||
               kind == MeleeCutTraceKind::InteriorWitness;
    }

    void begin(std::uint64_t lifetime, std::uint64_t attack,
               double witnessBladeFraction, MeleeSolidPose contactPose,
               SaberMotionTimeBasis basis) noexcept {
        *this = {};
        if (lifetime == 0 || attack == 0 || !std::isfinite(witnessBladeFraction) ||
            witnessBladeFraction < 0.0 || witnessBladeFraction > 1.0 ||
            basis == SaberMotionTimeBasis::Unavailable ||
            !normalizeMeleeSolidPose(contactPose) ||
            glm::length(contactPose.position) > 10000.0) return;
        actorLifetime = lifetime;
        attackId = attack;
        bladeFraction = witnessBladeFraction;
        lastBodyPose = contactPose;
        timeBasis = basis;
        kind = MeleeCutTraceKind::Candidate;
    }

    void breakContinuity() noexcept {
        if (active()) kind = MeleeCutTraceKind::ContinuityLost;
    }

    // Seed the *accepted* grip/body predecessor that preceded first physical
    // shell contact. It is not a contact-model interpolant. This supplies an
    // entry-side anchor if that material point was unambiguously outside.
    // Absence of a trustworthy predecessor leaves the entry side unknown.
    void seedAcceptedPreContact(const SaberGripPose& grip,
                                const MeleeSolidPose& pose,
                                double secondsBeforeContact) noexcept {
        if (!active() || count != 0 || hasSourcePredecessor) return;
        if (!std::isfinite(secondsBeforeContact) || secondsBeforeContact > 0.0 ||
            secondsBeforeContact < -double(SaberImpactMotionTracker::kMaxIntervalSeconds)) return;
        SaberGripPose admittedGrip = grip;
        MeleeSolidPose admittedBody = pose;
        if (!normalizeSaberGripPose(admittedGrip) ||
            !normalizeMeleeSolidPose(admittedBody)) return;
        const auto section = queryMeleeShellSection(admittedGrip, admittedBody);
        if (section.kind == MeleeShellSectionKind::Invalid) return;
        const auto point = glm::mix(section.bladeStartLocal,
                                    section.bladeEndLocal, bladeFraction);
        const auto classification = classifyMeleeShellPoint(point);
        if (classification.region != MeleeShellPointRegion::Outside) return;
        lastSourcePointLocal = point;
        lastSourceRegion = classification.region;
        lastSourceSeconds = secondsBeforeContact;
        lastSourceGrip = admittedGrip;
        lastSourceBody = admittedBody;
        lastSourceBladeAxisLocal = section.bladeEndLocal - section.bladeStartLocal;
        hasSourcePredecessor = true;
    }

    void observe(const SaberGripPose& grip, const MeleeSolidPose& pose,
                 double sourceSeconds, bool sourceEndpoint,
                 const MeleeSolidTrajectory* acceptedStepTrajectory = nullptr) noexcept {
        if (!active()) return;
        if (!std::isfinite(sourceSeconds) || sourceSeconds < observedSourceSeconds ||
            !std::isfinite(bladeFraction)) { breakContinuity(); return; }
        if (sourceSeconds > kMaxSourceSeconds) {
            kind = MeleeCutTraceKind::ExpiredUngraded;
            return;
        }
        SaberGripPose admittedGrip = grip;
        MeleeSolidPose admittedBody = pose;
        if (!normalizeSaberGripPose(admittedGrip) ||
            !normalizeMeleeSolidPose(admittedBody)) { breakContinuity(); return; }
        const auto section = queryMeleeShellSection(admittedGrip, admittedBody);
        if (section.kind == MeleeShellSectionKind::Invalid) { breakContinuity(); return; }
        MeleeCutSample sample;
        sample.secondsSinceContact = sourceSeconds;
        sample.section = section.kind;
        sample.sourceEndpoint = sourceEndpoint;
        sample.interiorLengthM = section.interiorLengthM;
        sample.interiorDepthM = section.interiorDepthM;
        sample.bladePointLocal = glm::mix(section.bladeStartLocal,
                                          section.bladeEndLocal, bladeFraction);
        if (!finiteMeleeVector(sample.bladePointLocal)) { breakContinuity(); return; }
        const auto point = classifyMeleeShellPoint(sample.bladePointLocal);
        if (point.region == MeleeShellPointRegion::Invalid) { breakContinuity(); return; }
        sample.pointRegion = point.region;
        // Reject mismatched duplicate accepted timestamps before mutating any
        // history or metric. Identical source endpoints do not count twice.
        if (sourceEndpoint && hasSourcePredecessor &&
            sourceSeconds <= lastSourceSeconds + 1.0e-9) {
            const auto axis = section.bladeEndLocal - section.bladeStartLocal;
            const auto oldAxis = lastSourceBladeAxisLocal;
            const auto localPointDifference = glm::length(
                sample.bladePointLocal - lastSourcePointLocal);
            const auto axisDifference = glm::length(axis - oldAxis);
            if (std::abs(sourceSeconds - lastSourceSeconds) <= 1.0e-9 &&
                localPointDifference <= 1.0e-5 && axisDifference <= 1.0e-5 &&
                glm::length(admittedBody.position - lastSourceBody.position) <= 1.0e-5 &&
                std::abs(glm::dot(admittedBody.orientation, lastSourceBody.orientation)) >=
                    1.0 - 1.0e-6)
                return;
            breakContinuity();
            return;
        }
        if (count == kMaxSamples) {
            kind = MeleeCutTraceKind::CapacityExceeded;
            return;
        }
        if (count != 0)
            bodyLocalPointTravelM += glm::length(sample.bladePointLocal - samples[count - 1].bladePointLocal);
        if (!std::isfinite(bodyLocalPointTravelM)) { breakContinuity(); return; }
        samples[count++] = sample;
        observedSourceSeconds = sourceSeconds;
        lastBodyPose = admittedBody;
        if (section.kind == MeleeShellSectionKind::Interior) {
            maxInteriorLengthM = std::max(maxInteriorLengthM, section.interiorLengthM);
            maxInteriorDepthM = std::max(maxInteriorDepthM, section.interiorDepthM);
            if (!sourceEndpoint && !sawInterior) {
                kind = MeleeCutTraceKind::ModelInteriorCandidate;
            }
        }
        if (!sourceEndpoint) return;
        const auto currentAxisLocal = section.bladeEndLocal - section.bladeStartLocal;
        if (hasSourcePredecessor) {
            admittedEndpointChordTravelM += glm::length(
                sample.bladePointLocal - lastSourcePointLocal);
            if (!std::isfinite(admittedEndpointChordTravelM)) {
                breakContinuity();
                return;
            }
            // The chord deviation is bounded for the *declared interpolation*
            // of two accepted source endpoints, NOT the actual unknown motion.
            // This is independent of model-only contact preview samples.
            const auto sweep = acceptedStepTrajectory
                ? queryMeleePhaseSourceSweep(lastSourceGrip, admittedGrip,
                    lastSourceBody, admittedBody, sourceSeconds - lastSourceSeconds,
                    bladeFraction, lastSourcePointLocal, sample.bladePointLocal,
                    *acceptedStepTrajectory)
                : queryMeleeSourceSweep(lastSourceGrip, admittedGrip,
                    lastSourceBody, admittedBody, sourceSeconds - lastSourceSeconds,
                    bladeFraction, lastSourcePointLocal, sample.bladePointLocal);
            sourceSweep.append(sweep);
            planeStability.observe(sweep, lastSourceBladeAxisLocal,
                currentAxisLocal, lastSourcePointLocal, sample.bladePointLocal,
                lastSourceRegion == MeleeShellPointRegion::Inside ||
                    point.region == MeleeShellPointRegion::Inside);
        }

        if (!sawInterior && hasSourcePredecessor &&
            lastSourceRegion == MeleeShellPointRegion::Outside &&
            point.region == MeleeShellPointRegion::Inside) {
            modeledEntry = queryMeleeShellModeledFace(lastSourcePointLocal,
                sample.bladePointLocal, MeleeShellPathDirection::Enter);
        }

        if (point.region == MeleeShellPointRegion::Inside &&
            section.kind == MeleeShellSectionKind::Interior) {
            sawInterior = true;
            // The depth of the FIXED point is the physical witness, not the
            // midpoint depth of some other part of the current blade section.
            maxEndpointInteriorDepthM = std::max(maxEndpointInteriorDepthM,
                                                 -point.maxOutwardDistanceM);
            const auto axis = section.bladeEndLocal - section.bladeStartLocal;
            if (finiteMeleeVector(axis) && glm::length(axis) > 1.0e-10) {
                haveAdmittedInteriorAxis = true;
                admittedInteriorAxisLocal = axis;
                admittedInteriorPointLocal = sample.bladePointLocal;
            }
            kind = MeleeCutTraceKind::InteriorWitness;
        } else if (sawInterior && point.region == MeleeShellPointRegion::Outside) {
            // Source-endpoint separation is real; the boundary crossing and
            // side are only modeled using the chord between those endpoints.
            if (hasSourcePredecessor &&
                lastSourceRegion == MeleeShellPointRegion::Inside)
                modeledExit = queryMeleeShellModeledFace(lastSourcePointLocal,
                    sample.bladePointLocal, MeleeShellPathDirection::Exit);
            exitTopology = classifyMeleeShellExitTopology(modeledEntry,
                modeledExit, maxEndpointInteriorDepthM);
            if (exitTopology == MeleeShellExitTopology::ThroughShellChordModel &&
                haveAdmittedInteriorAxis) {
                planeProposal = proposeMeleeCutPlane(modeledEntry, modeledExit,
                    admittedInteriorAxisLocal, currentAxisLocal,
                    admittedInteriorPointLocal);
                planeStability.finalize(planeProposal, sourceSweep);
            }
            kind = exitTopology == MeleeShellExitTopology::ThroughShellChordModel
                ? MeleeCutTraceKind::ModelTwoSidedCandidate
                : exitTopology == MeleeShellExitTopology::SameFaceWithdrawal
                    ? MeleeCutTraceKind::SameSideWithdrawal
                    : MeleeCutTraceKind::SeparatedAfterInterior;
        }
        // Model-only samples never influence the accepted-endpoint side path.
        hasSourcePredecessor = true;
        lastSourcePointLocal = sample.bladePointLocal;
        lastSourceRegion = point.region;
        lastSourceSeconds = sourceSeconds;
        lastSourceGrip = admittedGrip;
        lastSourceBody = admittedBody;
        lastSourceBladeAxisLocal = currentAxisLocal;
    }
};

} // namespace mdojo
