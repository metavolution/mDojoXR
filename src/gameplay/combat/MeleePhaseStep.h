#pragma once

// Exact-melee research: bounded subdivision of one accepted rules interval.
// Admission of a NEW attack remains at the interval endpoint. An already
// admitted Rev may commit to Dash inside the interval; a timed-out Dash may
// transition to Recover. No collision, score, or renderer ownership here.

#include <array>
#include <algorithm>
#include <cmath>
#include <limits>
#include <cstdint>

#include "gameplay/combat/MeleeSolidObservation.h"

namespace mdojo {

struct MeleePhaseSpan {
    MeleeRotorPhase phase = MeleeRotorPhase::Hover;
    double beginFraction = 0.0;
    double endFraction = 0.0;
    double timerAtBeginSeconds = 0.0;
};

struct MeleePhaseStep {
    static constexpr std::size_t kCapacity = 4; // Rev -> Dash -> Recover -> Hover
    std::array<MeleePhaseSpan, kCapacity> spans{};
    std::uint8_t count = 0;
    MeleeRotorPhase endPhase = MeleeRotorPhase::Hover;
    double endTimerSeconds = 0.0;
    bool valid = false;
};

[[nodiscard]] inline MeleePhaseStep planMeleePhaseStep(
    MeleeRotorPhase initial, double timerSeconds, double dtSeconds,
    double revSeconds, double dashSeconds, double recoverSeconds) noexcept {
    MeleePhaseStep out;
    if (!std::isfinite(timerSeconds) || timerSeconds < 0.0 ||
        !std::isfinite(dtSeconds) || dtSeconds <= 0.0 ||
        !std::isfinite(revSeconds) || revSeconds <= 0.0 ||
        !std::isfinite(dashSeconds) || dashSeconds <= 0.0 ||
        !std::isfinite(recoverSeconds) || recoverSeconds <= 0.0 ||
        (initial != MeleeRotorPhase::Hover && initial != MeleeRotorPhase::Rev &&
         initial != MeleeRotorPhase::Dash && initial != MeleeRotorPhase::Recover)) return out;

    auto phase = initial;
    double elapsed = 0.0;
    double timer = timerSeconds;
    // At most three transitions (Rev->Dash->Recover->Hover). A zero-length
    // transition advances the state but never creates a phantom swept segment.
    for (unsigned attempt = 0; attempt < MeleePhaseStep::kCapacity + 3 && elapsed < dtSeconds; ++attempt) {
        const double limit = phase == MeleeRotorPhase::Rev ? revSeconds :
                             phase == MeleeRotorPhase::Dash ? dashSeconds :
                             phase == MeleeRotorPhase::Recover ? recoverSeconds :
                             std::numeric_limits<double>::infinity();
        const double phaseLeft = std::max(0.0, limit - timer);
        const double remaining = dtSeconds - elapsed;
        const double slice = std::min(remaining, phaseLeft);
        if (slice > 0.0) {
            if (out.count == MeleePhaseStep::kCapacity) return {};
            out.spans[out.count++] = {phase, elapsed / dtSeconds,
                                     (elapsed + slice) / dtSeconds, timer};
            elapsed += slice;
            timer += slice;
        }
        if (elapsed >= dtSeconds) break;
        // Hover does not enter Rev here: only the fair endpoint scheduler may
        // admit a new attack, preventing retrospective pressure in this step.
        if (phase == MeleeRotorPhase::Hover) return {};
        phase = phase == MeleeRotorPhase::Rev ? MeleeRotorPhase::Dash :
                phase == MeleeRotorPhase::Dash ? MeleeRotorPhase::Recover :
                                                  MeleeRotorPhase::Hover;
        timer = 0.0;
    }
    if (out.count == 0 || elapsed < dtSeconds ||
        !std::isfinite(elapsed) || !std::isfinite(timer)) return {};
    // A transition exactly at the accepted endpoint is committed there; no
    // artificial zero-width segment or lost fraction is produced.
    if (phase == MeleeRotorPhase::Rev && timer >= revSeconds) {
        phase = MeleeRotorPhase::Dash;
        timer = 0.0;
    } else if (phase == MeleeRotorPhase::Dash && timer >= dashSeconds) {
        phase = MeleeRotorPhase::Recover;
        timer = 0.0;
    } else if (phase == MeleeRotorPhase::Recover && timer >= recoverSeconds) {
        phase = MeleeRotorPhase::Hover;
        timer = 0.0;
    }
    out.spans[out.count - 1].endFraction = 1.0;
    out.endPhase = phase;
    out.endTimerSeconds = timer;
    out.valid = true;
    return out;
}

} // namespace mdojo
