#pragma once

// BasicDrillPolicy — bounded cross-session adaptation for Basic's soft
// Reach -> Defense -> Mixed curriculum.
//
// Movement analytics and CareerProfile already decide *what* the carried
// training focus is. SessionTuning transports only that resolved, bounded
// intent into gameplay. This helper owns the next policy step: how strongly a
// Basic drill should bias its presentation/training cadence without changing
// collision, score, damage, AI, recording, or run termination.
//
// The policy deliberately rewards the desired technique with extra curriculum
// credit instead of hard-gating progress on it. A symmetry-focused player can
// still finish with saber deflections if off-hand tracking/use is unavailable;
// clean off-hand blocks simply advance the focused drill faster. Smoothness is
// analogous: rough cuts still count, while evidence-backed smooth cuts earn
// bonus curriculum credit. Reach focus needs no bonus-credit shortcut because
// the existing ReachCoverage warp already moves the target toward cold zones;
// it therefore asks for additional repetitions instead.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "gameplay/SessionTuning.h"

namespace mdojo {

inline constexpr std::uint32_t kBasicDrillBaseReachTargetHits = 5;
inline constexpr std::uint32_t kBasicDrillBaseDefenseActions = 3;
inline constexpr std::uint32_t kBasicDrillBaseMixedTargetHits = 3;
inline constexpr std::uint32_t kBasicDrillBaseMixedDefenses = 2;

enum class BasicDrillFocus : std::uint8_t {
    None,
    Reach,
    Symmetry,
    Smoothness,
};

struct BasicDrillPolicy {
    BasicDrillFocus focus = BasicDrillFocus::None;
    float strength01 = 0.0f;

    std::uint32_t reachTargetGoal = kBasicDrillBaseReachTargetHits;
    std::uint32_t defenseGoal = kBasicDrillBaseDefenseActions;
    std::uint32_t mixedTargetGoal = kBasicDrillBaseMixedTargetHits;
    std::uint32_t mixedDefenseGoal = kBasicDrillBaseMixedDefenses;

    // Fractional extra curriculum credit per qualifying action. Callers keep a
    // tiny carry accumulator so e.g. 0.5 emphasis deterministically grants one
    // extra credit every two qualifying actions rather than relying on RNG.
    float offHandBlockBonusCredit = 0.0f;
    float smoothTargetBonusCredit = 0.0f;
};

[[nodiscard]] inline std::uint32_t quantizedBasicDrillGoalExtra(
    float strength01, std::uint32_t maxExtra) noexcept {
    if (maxExtra == 0) return 0;
    const float strength = std::clamp(strength01, 0.0f, 1.0f);
    return static_cast<std::uint32_t>(
        std::floor(strength * static_cast<float>(maxExtra) + 0.5f));
}

[[nodiscard]] inline BasicDrillPolicy resolveBasicDrillPolicy(
    const SessionTuning& tuning) noexcept {
    const float reach = std::clamp(tuning.reachEmphasis, 0.0f, 1.0f);
    const float symmetry = std::clamp(tuning.symmetryEmphasis, 0.0f, 1.0f);
    const float smoothness = std::clamp(tuning.smoothnessEmphasis, 0.0f, 1.0f);

    BasicDrillPolicy out;
    // TrainingFocus raises at most one knob, but the gameplay seam is public
    // and contract callers may provide arbitrary values. Resolve a dominant
    // focus deterministically rather than letting multiple adaptive branches
    // stack into an unexpectedly hard drill. Ties intentionally keep the
    // first pillar in this stable ordering.
    const float strongest = std::max({reach, symmetry, smoothness});
    if (strongest <= 0.0f) return out;

    out.strength01 = strongest;
    if (reach == strongest) {
        out.focus = BasicDrillFocus::Reach;
        // More repetitions are useful here because target placement is already
        // biased toward least-trained cells. Full emphasis remains bounded at
        // 8 Reach cuts and 5 Mixed cuts.
        out.reachTargetGoal += quantizedBasicDrillGoalExtra(strongest, 3);
        out.mixedTargetGoal += quantizedBasicDrillGoalExtra(strongest, 2);
    } else if (symmetry == strongest) {
        out.focus = BasicDrillFocus::Symmetry;
        // Full emphasis asks for five Defense credits / four Mixed credits.
        // Off-hand blocks can earn a second credit at full emphasis, keeping
        // desired bilateral behavior efficient without making it mandatory.
        out.defenseGoal += quantizedBasicDrillGoalExtra(strongest, 2);
        out.mixedDefenseGoal += quantizedBasicDrillGoalExtra(strongest, 2);
        out.offHandBlockBonusCredit = strongest;
    } else {
        out.focus = BasicDrillFocus::Smoothness;
        // The extra goal volume counterbalances the bonus credit below: at full
        // emphasis five clean Reach cuts still complete roughly one phase,
        // while rough cuts remain possible but require more repetitions.
        out.reachTargetGoal += quantizedBasicDrillGoalExtra(strongest, 4);
        out.mixedTargetGoal += quantizedBasicDrillGoalExtra(strongest, 2);
        out.smoothTargetBonusCredit = strongest;
    }
    return out;
}

[[nodiscard]] inline std::uint32_t accumulateBasicDrillBonusCredit(
    float creditPerAction,
    std::uint32_t qualifyingActions,
    float& carry) noexcept {
    if (qualifyingActions == 0 || creditPerAction <= 0.0f) return 0;
    carry += std::clamp(creditPerAction, 0.0f, 1.0f) *
             static_cast<float>(qualifyingActions);
    const auto whole = static_cast<std::uint32_t>(std::floor(carry));
    carry -= static_cast<float>(whole);
    return whole;
}

}  // namespace mdojo
