#pragma once

// B2c2: bounded, read-only accepted-step chronology for one exact melee actor.
// Times are fractions of ONE canonical rules step, never render interpolation.
// This does not own attack tickets, score, or new persistence. Independent
// returned-bolt absorption and an actor's dash result may both occur; ordering
// alone cannot invent a drone kill, cut, stun, or player immunity.

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "gameplay/combat/MeleeExactAuthority.h"

namespace mdojo {

enum class MeleeTimelineKind : std::uint8_t {
    BladeCore, BladeAssisted, HeadContact, ReturnedArmor, DashTimeout
};

struct MeleeTimelineEvent {
    MeleeTimelineKind kind = MeleeTimelineKind::DashTimeout;
    double timeLower = 0.0, timeUpper = 0.0;
    // Only ReturnedArmor uses a bolt slot; never infer actor identity from the
    // original shooter of a deflected bolt.
    std::uint8_t boltSlot = 0xff;
};

struct MeleeStepChronology {
    static constexpr std::size_t kMaxReturnedBolts = 12;
    static constexpr std::size_t kMaxEvents = kMaxReturnedBolts + 1;
    static constexpr double kTieFraction = MeleeRotorPolicy::kChronologyTieFraction;

    std::array<MeleeTimelineEvent, kMaxEvents> events{};
    std::uint8_t count = 0;
    std::uint64_t actorLifetime = 0, attackId = 0;
    bool active = false, sealed = false, ordered = true, overflow = false;

    void begin(std::uint64_t lifetime, std::uint64_t attack) noexcept {
        count = 0;
        actorLifetime = lifetime;
        attackId = attack;
        active = lifetime != 0;
        sealed = false;
        ordered = true;
        overflow = false;
    }

    [[nodiscard]] bool append(MeleeTimelineEvent event) noexcept {
        if (!active || sealed || count >= kMaxEvents ||
            !std::isfinite(event.timeLower) || !std::isfinite(event.timeUpper) ||
            event.timeLower < 0.0 || event.timeUpper > 1.0 ||
            event.timeLower > event.timeUpper ||
            (event.kind == MeleeTimelineKind::ReturnedArmor && event.boltSlot >= kMaxReturnedBolts) ||
            (event.kind != MeleeTimelineKind::ReturnedArmor && event.boltSlot != 0xff)) {
            overflow = true;
            return false;
        }
        // Each returned bolt can be consumed only once in this step. The
        // projectile pool retains the authoritative active/inactive lifetime.
        if (event.kind == MeleeTimelineKind::ReturnedArmor) {
            for (std::size_t i = 0; i < count; ++i)
                if (events[i].kind == event.kind && events[i].boltSlot == event.boltSlot) {
                    overflow = true;
                    return false;
                }
        } else {
            for (std::size_t i = 0; i < count; ++i)
                if (events[i].kind != MeleeTimelineKind::ReturnedArmor) {
                    overflow = true; // one actor terminal event per accepted step
                    return false;
                }
        }
        events[count++] = event;
        return true;
    }

    // Stable chronological read projection. Overlapping numerical time
    // brackets remain explicitly unordered: sorting their lower endpoints
    // does NOT certify physical precedence or authorize a technique grade.
    void seal() noexcept {
        if (!active || sealed) return;
        for (std::size_t i = 1; i < count; ++i) {
            const MeleeTimelineEvent v = events[i];
            std::size_t j = i;
            while (j > 0 && (events[j - 1].timeLower > v.timeLower ||
                   (events[j - 1].timeLower == v.timeLower &&
                    static_cast<unsigned>(events[j - 1].kind) > static_cast<unsigned>(v.kind)))) {
                events[j] = events[j - 1];
                --j;
            }
            events[j] = v;
        }
        ordered = !overflow;
        for (std::size_t i = 1; i < count; ++i)
            if (events[i - 1].timeUpper + kTieFraction >= events[i].timeLower)
                ordered = false;
        sealed = true;
    }
};

enum class MeleePendingKind : std::uint8_t {
    None, Continue, Contact, Timeout, CancelUncertain
};

struct MeleePendingStep {
    MeleePendingKind kind = MeleePendingKind::None;
    MeleeExactDecision decision{};
    std::uint64_t actorLifetime = 0, attackId = 0;
    MeleeRotorPhase afterTimeoutPhase = MeleeRotorPhase::Recover;
    double afterTimeoutTimerSeconds = 0.0;
};

} // namespace mdojo
