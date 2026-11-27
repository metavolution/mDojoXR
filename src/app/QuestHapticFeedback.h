#pragma once

// QuestHapticFeedback — backend-neutral mapping from completed gameplay cues
// to short controller pulses. Gameplay owns the cue; the Quest host decides
// whether a live physical controller should acknowledge it. No haptic can
// change score/session truth and replay does not manufacture physical output.

#include <cstdint>
#include <optional>

#include "gameplay/PresentationCue.h"

namespace mdojo {

enum class QuestHapticHand {
    Left,
    Right,
    Both,
};

struct QuestHapticPulse {
    QuestHapticHand hand = QuestHapticHand::Right;
    float amplitude = 0.0f;
    float durationSeconds = 0.0f;
    float frequency = 0.0f;
};

[[nodiscard]] inline std::optional<QuestHapticPulse> questHapticPulseForCue(
    CueId cue) noexcept {
    switch (cue) {
        case CueId::PracticeTargetHit:
            return QuestHapticPulse{QuestHapticHand::Right, 0.55f, 0.035f, 0.0f};
        case CueId::PracticeRoundComplete:
            return QuestHapticPulse{QuestHapticHand::Both, 0.34f, 0.075f, 0.0f};
        case CueId::BasicDrillComplete:
            return QuestHapticPulse{QuestHapticHand::Both, 0.46f, 0.110f, 0.0f};
        case CueId::BasicPlayerDefeated:
            return QuestHapticPulse{QuestHapticHand::Both, 0.78f, 0.165f, 0.0f};
        case CueId::BasicPlayerRecovered:
            return QuestHapticPulse{QuestHapticHand::Both, 0.28f, 0.080f, 0.0f};
        case CueId::BoltDeflect:
            return QuestHapticPulse{QuestHapticHand::Right, 0.45f, 0.025f, 0.0f};
        case CueId::DroneDestroyed:
            return QuestHapticPulse{QuestHapticHand::Right, 0.65f, 0.045f, 0.0f};
        case CueId::MeleeStopUngraded:
            // Gentle non-cut acknowledgement, not blade resistance physics.
            return QuestHapticPulse{QuestHapticHand::Right, 0.23f, 0.026f, 0.0f};
        case CueId::ModeledArcadeCut:
            return QuestHapticPulse{QuestHapticHand::Right, 0.58f, 0.062f, 0.0f};
        case CueId::OffHandBlock:
            return QuestHapticPulse{QuestHapticHand::Left, 0.45f, 0.035f, 0.0f};
        case CueId::PlayerHit:
            return QuestHapticPulse{QuestHapticHand::Both, 0.55f, 0.070f, 0.0f};
        case CueId::WellnessStationReached:
            return QuestHapticPulse{QuestHapticHand::Right, 0.25f, 0.025f, 0.0f};
        case CueId::WellnessHoldComplete:
            return QuestHapticPulse{QuestHapticHand::Both, 0.22f, 0.035f, 0.0f};
        case CueId::MarksmanCharge:
        case CueId::BuzzsawRev:
        case CueId::BuzzsawLunge:
        case CueId::BoltFire:
        case CueId::WellnessBreathInhale:
        case CueId::WellnessBreathExhale:
        case CueId::MovementPrompt:
        case CueId::ReachFocus:
        case CueId::ReachCalibrationSampling:
        case CueId::ReachCalibrationCommitted:
        case CueId::ReachCalibrationRejected:
        case CueId::TrackingResumed:
            return std::nullopt;
    }
    return std::nullopt;
}

// A deterministic, fixed-size whole-step admission. Several simultaneous
// cues may target the same controller (especially in Mixed). OpenXR host
// submission occurs ONCE per tracked hand, with the most important fact
// taking precedence instead of overwriting haptic actions in cue order.
// Cues with no physical-contact meaning (Rev, Dash, Fire) stay audio/visual.
[[nodiscard]] constexpr std::uint8_t questHapticPriority(CueId cue) noexcept {
    switch (cue) {
        case CueId::PlayerHit:
        case CueId::BasicPlayerDefeated: return 100;
        case CueId::ModeledArcadeCut: return 85;
        case CueId::DroneDestroyed: return 80;
        case CueId::BasicDrillComplete: return 75;
        case CueId::BoltDeflect:
        case CueId::OffHandBlock: return 70;
        case CueId::PracticeTargetHit: return 65;
        case CueId::MeleeStopUngraded: return 60;
        case CueId::PracticeRoundComplete:
        case CueId::BasicPlayerRecovered: return 55;
        case CueId::WellnessHoldComplete:
        case CueId::WellnessStationReached: return 40;
        default: return 0;
    }
}

struct QuestHapticStep {
    std::optional<QuestHapticPulse> left;
    std::optional<QuestHapticPulse> right;
    std::uint8_t leftPriority = 0;
    std::uint8_t rightPriority = 0;

    void observe(CueId id) noexcept {
        const auto pulse = questHapticPulseForCue(id);
        if (!pulse) return;
        const std::uint8_t priority = questHapticPriority(id);
        const auto choose = [&](std::optional<QuestHapticPulse>& selected,
                                std::uint8_t& selectedPriority) {
            if (!selected || priority > selectedPriority ||
                (priority == selectedPriority &&
                 pulse->amplitude > selected->amplitude)) {
                selected = pulse;
                selectedPriority = priority;
            }
        };
        if (pulse->hand == QuestHapticHand::Left ||
            pulse->hand == QuestHapticHand::Both) choose(left, leftPriority);
        if (pulse->hand == QuestHapticHand::Right ||
            pulse->hand == QuestHapticHand::Both) choose(right, rightPriority);
    }
};

}  // namespace mdojo
