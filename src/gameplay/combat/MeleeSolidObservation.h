#pragma once

// B2b: bounded, ungraded evidence against the declared buzzsaw solids.
// This is deliberately NOT an alternate kill/score authority: the existing
// spherical campaign interception remains the published gameplay policy until
// exact contact, traversal and fragment mechanics are admitted together.
// Both heads and saber use the same accepted-step clock and body/rotor pose.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "gameplay/combat/MeleeSolidContact.h"

namespace mdojo {

// Spins are authored rules-time values, not independent renderer animation.
// The telegraph is a linear angular-speed ramp; integrating the ramp avoids
// frame-rate-dependent rotor phase when accepted step durations change.
struct MeleeRotorPolicy {
    static constexpr const char* kRevision = "buzzsaw-rotor-v1";
    static constexpr double kHoverRadiansPerSecond = 2.0;
    static constexpr double kRevStartRadiansPerSecond = 4.0;
    static constexpr double kRevFullRadiansPerSecond = 24.0;
    static constexpr double kLungeRadiansPerSecond = 24.0;
    static constexpr double kRecoverRadiansPerSecond = 5.0;
    static constexpr double kMaxContinuousStepSeconds = 0.1;
    static constexpr double kChronologyTieFraction = 1.0e-5;
    // Explicit contact-probe envelope, not a biometric measurement or proof
    // of a complete head/body collision response.
    static constexpr double kHeadProbeRadiusM = 0.105;
};

enum class MeleeRotorPhase : std::uint8_t { Hover, Rev, Dash, Recover };

[[nodiscard]] inline double meleeRotorAdvance(MeleeRotorPhase phase, double timerSeconds,
                                               double elapsedSeconds, double revSeconds) noexcept {
    if (!std::isfinite(timerSeconds) || !std::isfinite(elapsedSeconds) ||
        !std::isfinite(revSeconds) || timerSeconds < 0 || elapsedSeconds < 0)
        return 0.0;
    switch (phase) {
    case MeleeRotorPhase::Hover:
        return MeleeRotorPolicy::kHoverRadiansPerSecond * elapsedSeconds;
    case MeleeRotorPhase::Dash:
        return MeleeRotorPolicy::kLungeRadiansPerSecond * elapsedSeconds;
    case MeleeRotorPhase::Recover:
        return MeleeRotorPolicy::kRecoverRadiansPerSecond * elapsedSeconds;
    case MeleeRotorPhase::Rev: {
        if (revSeconds <= 0.0) return MeleeRotorPolicy::kRevFullRadiansPerSecond * elapsedSeconds;
        const double start = std::clamp(timerSeconds, 0.0, revSeconds);
        const double end = std::clamp(timerSeconds + elapsedSeconds, 0.0, revSeconds);
        const double rampTime = end - start;
        // If the authored timer was already beyond the ramp, only this new
        // interval contributes at full speed; never integrate stale overshoot.
        const double above = std::max(0.0, elapsedSeconds - rampTime);
        const double gain = MeleeRotorPolicy::kRevFullRadiansPerSecond -
                            MeleeRotorPolicy::kRevStartRadiansPerSecond;
        return MeleeRotorPolicy::kRevStartRadiansPerSecond * rampTime +
               gain * (end * end - start * start) / (2.0 * revSeconds) +
               MeleeRotorPolicy::kRevFullRadiansPerSecond * above;
    }
    }
    return 0.0;
}

enum class MeleeSolidObservationKind : std::uint8_t {
    Unavailable, NoContact, BladeCore, BladeAssisted, Head, Indeterminate
};

struct MeleeSolidObservation {
    bool sampled = false;
    MeleeRotorPhase phase = MeleeRotorPhase::Hover;
    MeleeSolidContact blade{}, head{};
    MeleeSolidObservationKind kind = MeleeSolidObservationKind::Unavailable;
    // Earliest witnessed contact only. No traversal, cut plane, damage or grade.
    double timeLower = 0.0, timeUpper = 1.0;
};

[[nodiscard]] inline MeleeSolidObservation observeMeleeSolidStep(
    const MeleeSolidMotion& motion, MeleeRotorPhase phase,
    const SaberImpactMotion* saberMotion, bool bladeTracked, SaberContactMode bladeMode,
    const glm::dvec3& previousHead, const glm::dvec3& currentHead,
    bool headTracked, bool headHistoryValid) noexcept {
    MeleeSolidObservation out;
    out.sampled = true;
    out.phase = phase;

    // Invalid/unavailable observations never create a certified miss. A source
    // break permits endpoint overlap only, as enforced by the pure queries.
    out.blade.status = MeleeSolidContactStatus::Unavailable;
    out.head.status = MeleeSolidContactStatus::Unavailable;
    if (bladeTracked && saberMotion)
        out.blade = queryMeleeBladeSolidContact(motion, *saberMotion, bladeMode);
    if (headTracked)
        out.head = queryMeleeSphereSolidContact(
            motion, previousHead, currentHead, MeleeRotorPolicy::kHeadProbeRadiusM, headHistoryValid);

    const auto uncertain = [](MeleeSolidContactStatus s) noexcept {
        return s == MeleeSolidContactStatus::Unresolved ||
               s == MeleeSolidContactStatus::InvalidInput;
    };
    if (uncertain(out.blade.status) || uncertain(out.head.status)) {
        out.kind = MeleeSolidObservationKind::Indeterminate;
        return out;
    }
    if (out.blade.status == MeleeSolidContactStatus::Unavailable ||
        out.head.status == MeleeSolidContactStatus::Unavailable) {
        out.kind = MeleeSolidObservationKind::Unavailable;
        return out;
    }
    const bool blade = out.blade.contact(), head = out.head.contact();
    if (!blade && !head) { out.kind = MeleeSolidObservationKind::NoContact; return out; }
    const auto chooseBlade = [&]() noexcept {
        out.kind = out.blade.physicalCoreOverlap
            ? MeleeSolidObservationKind::BladeCore
            : MeleeSolidObservationKind::BladeAssisted;
        out.timeLower = out.blade.timeLower;
        out.timeUpper = out.blade.timeUpper;
    };
    const auto chooseHead = [&]() noexcept {
        out.kind = MeleeSolidObservationKind::Head;
        out.timeLower = out.head.timeLower;
        out.timeUpper = out.head.timeUpper;
    };
    if (blade && !head) { chooseBlade(); return out; }
    if (head && !blade) { chooseHead(); return out; }

    const double tie = MeleeRotorPolicy::kChronologyTieFraction;
    if (out.blade.timeUpper + tie < out.head.timeLower) chooseBlade();
    else if (out.head.timeUpper + tie < out.blade.timeLower) chooseHead();
    else if (std::abs(out.blade.timeUpper - out.head.timeUpper) <= tie &&
             std::abs(out.blade.timeLower - out.head.timeLower) <= tie) {
        // Explicit tie: verified physical core has priority, never assistance.
        if (out.blade.physicalCoreOverlap) chooseBlade();
        else chooseHead();
    } else {
        // Overlapping uncertain brackets: neither ordering is established.
        out.kind = MeleeSolidObservationKind::Indeterminate;
        out.timeLower = std::min(out.blade.timeLower, out.head.timeLower);
        out.timeUpper = std::max(out.blade.timeUpper, out.head.timeUpper);
    }
    return out;
}

} // namespace mdojo
