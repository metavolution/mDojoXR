#pragma once

// BasicDrillProgress — one bounded owner for Basic's Reach -> Defense -> Mixed
// curriculum state.
//
// The surrounding Basic game owns physical interactions (target cuts, saber
// deflections, off-hand blocks) and score. This component owns only how those
// already-authoritative actions become soft-curriculum progress. Keeping the
// phase gate and fractional adaptive-credit carry together is important: a
// smooth target cut during Defense, or an off-hand block during Reach, is still
// valid gameplay but must not silently consume credit that belongs to a later
// curriculum phase.
//
// No renderer, persistence, tracking, combat-arena, or score dependencies.

#include <algorithm>
#include <cstdint>
#include <limits>

#include "gameplay/BasicDrillPolicy.h"

namespace mdojo {

inline constexpr float kBasicDrillPhaseFlashSeconds = 0.85f;
inline constexpr float kBasicDrillCompleteFlashSeconds = 1.40f;

enum class BasicDrillPhase : std::uint8_t {
    Reach,
    Defense,
    Mixed,
};

[[nodiscard]] inline const char* basicDrillPhaseName(BasicDrillPhase phase) noexcept {
    switch (phase) {
        case BasicDrillPhase::Reach: return "reach";
        case BasicDrillPhase::Defense: return "defense";
        case BasicDrillPhase::Mixed: return "mixed";
    }
    return "reach";
}

[[nodiscard]] inline const char* basicDrillFocusName(BasicDrillFocus focus) noexcept {
    switch (focus) {
        case BasicDrillFocus::None: return "none";
        case BasicDrillFocus::Reach: return "reach";
        case BasicDrillFocus::Symmetry: return "symmetry";
        case BasicDrillFocus::Smoothness: return "smoothness";
    }
    return "none";
}

// Frame/read projection consumed by Desktop/Quest presentation. It is live
// progress only and never becomes an alternate score or session-termination
// authority.
struct BasicDrillModel {
    bool            available = false;
    BasicDrillPhase phase = BasicDrillPhase::Reach;
    BasicDrillFocus focus = BasicDrillFocus::None;
    float           focusStrength01 = 0.0f;
    std::uint32_t   drillIndex = 0;
    std::uint32_t   targetHits = 0;
    std::uint32_t   targetHitGoal = 0;
    std::uint32_t   defenses = 0;
    std::uint32_t   defenseGoal = 0;
    std::uint32_t   completedDrills = 0;
    float           phaseFlash01 = 0.0f;
    float           completionFlash01 = 0.0f;
    bool            spatialSymmetryQualified = false;
};

// End-of-run curriculum interpretation. Physical-action counts remain distinct
// from curriculum credits because adaptive focus may award bounded extra credit.
// The final in-progress phase is retained so a short/interrupted-but-reviewable
// run is not flattened into only a completed-cycle count.
struct BasicDrillSessionSummary {
    bool            available = false;
    BasicDrillFocus focus = BasicDrillFocus::None;
    float           focusStrength01 = 0.0f;
    std::uint32_t   completedDrills = 0;
    std::uint32_t   targetActions = 0;
    std::uint32_t   defenseActions = 0;
    std::uint32_t   targetCurriculumCredits = 0;
    std::uint32_t   defenseCurriculumCredits = 0;
    std::uint32_t   adaptiveBonusCredits = 0;
    std::uint32_t   spatialSymmetryQualifiedBlocks = 0;
    BasicDrillPhase finalPhase = BasicDrillPhase::Reach;
    std::uint32_t   phaseTargetCredits = 0;
    std::uint32_t   phaseTargetGoal = 0;
    std::uint32_t   phaseDefenseCredits = 0;
    std::uint32_t   phaseDefenseGoal = 0;
};

struct BasicDrillObservation {
    bool phaseChanged = false;
    bool drillCompleted = false;
};

// ============================================================================
// [EDUCATIONAL: Phase-Gated Curriculum Automaton & Fractional Bonus Carry]
// ----------------------------------------------------------------------------
// 1. Strict Separation of Physical Score vs. Pedagogical Progress:
//    Every valid cut or block always increments `m_targetActions` or
//    `m_defenseActions` (preserving honest telemetry), but only advances the
//    curriculum state machine (`Reach -> Defense -> Mixed -> Reach`) when the
//    action matches the active phase's pedagogical objective.
// 2. Bresenham-Style Fractional Bonus Carry:
//    When an adaptive coaching focus (e.g., `Smoothness` or `Symmetry`) grants
//    a fractional bonus credit per qualified action, `m_smoothCreditCarry` and
//    `m_symmetryCreditCarry` accumulate the fractional remainder across actions
//    within valid phases. Gating carry accumulation during non-matching phases
//    prevents a player from "banking" hidden curriculum advancement out-of-phase.
// ============================================================================
class BasicDrillProgress {
public:
    void tick(float dt) noexcept {
        if (dt <= 0.0f) return;
        m_phaseFlashSeconds = std::max(0.0f, m_phaseFlashSeconds - dt);
        m_completeFlashSeconds = std::max(0.0f, m_completeFlashSeconds - dt);
    }

    // One physical target cut. It is always counted as a session action, but it
    // can advance curriculum state only in Reach/Mixed. Smoothness bonus carry
    // is deliberately untouched during Defense.
    [[nodiscard]] BasicDrillObservation observeTargetAction(
        const BasicDrillPolicy& policy, bool smoothnessQualified) noexcept {
        saturatingAdd(m_targetActions, 1);
        if (m_phase == BasicDrillPhase::Defense) return {};

        std::uint32_t bonus = 0;
        if (policy.focus == BasicDrillFocus::Smoothness && smoothnessQualified &&
            policy.smoothTargetBonusCredit > 0.0f) {
            bonus = accumulateBasicDrillBonusCredit(
                policy.smoothTargetBonusCredit, 1, m_smoothCreditCarry);
        }

        const std::uint32_t goal = m_phase == BasicDrillPhase::Reach
            ? policy.reachTargetGoal
            : policy.mixedTargetGoal;
        const AppliedCredits applied = applyCredits(m_targetHits, goal, 1, bonus);
        saturatingAdd(m_targetCurriculumCredits, applied.total());
        saturatingAdd(m_adaptiveBonusCredits, applied.bonus);

        if (m_phase == BasicDrillPhase::Reach && m_targetHits >= goal) {
            enterPhase(BasicDrillPhase::Defense);
            return {.phaseChanged = true};
        }
        return completeMixedIfReady(policy);
    }

    // One completed arena step may contain multiple defenses. As above, the
    // physical actions are always counted, while Defense/Mixed alone may spend
    // curriculum credit or advance the symmetry bonus carry.
    [[nodiscard]] BasicDrillObservation observeDefenseActions(
        const BasicDrillPolicy& policy,
        std::uint32_t deflections,
        std::uint32_t offHandBlocks,
        bool spatialSymmetryQualified = false) noexcept {
        m_lastSpatialSymmetryQualified = spatialSymmetryQualified;
        if (offHandBlocks > 0 && spatialSymmetryQualified) {
            saturatingAdd(m_spatialSymmetryQualifiedBlocks, offHandBlocks);
        }
        const std::uint32_t physical = saturatingSum(deflections, offHandBlocks);
        saturatingAdd(m_defenseActions, physical);
        if (physical == 0 || m_phase == BasicDrillPhase::Reach) return {};

        std::uint32_t bonus = 0;
        if (policy.focus == BasicDrillFocus::Symmetry && offHandBlocks > 0 &&
            policy.offHandBlockBonusCredit > 0.0f) {
            bonus = accumulateBasicDrillBonusCredit(
                policy.offHandBlockBonusCredit, offHandBlocks, m_symmetryCreditCarry);
        }

        const std::uint32_t goal = m_phase == BasicDrillPhase::Defense
            ? policy.defenseGoal
            : policy.mixedDefenseGoal;
        const AppliedCredits applied = applyCredits(m_defenses, goal, physical, bonus);
        saturatingAdd(m_defenseCurriculumCredits, applied.total());
        saturatingAdd(m_adaptiveBonusCredits, applied.bonus);

        if (m_phase == BasicDrillPhase::Defense && m_defenses >= goal) {
            enterPhase(BasicDrillPhase::Mixed);
            return {.phaseChanged = true};
        }
        return completeMixedIfReady(policy);
    }

    [[nodiscard]] BasicDrillModel model(const BasicDrillPolicy& policy) const noexcept {
        BasicDrillModel out;
        out.available = true;
        out.phase = m_phase;
        out.focus = policy.focus;
        out.focusStrength01 = policy.strength01;
        out.drillIndex = m_completedDrills == std::numeric_limits<std::uint32_t>::max()
            ? m_completedDrills
            : m_completedDrills + 1;
        out.completedDrills = m_completedDrills;
        out.targetHits = m_targetHits;
        out.defenses = m_defenses;
        assignPhaseGoals(policy, out.targetHitGoal, out.defenseGoal);
        out.phaseFlash01 = normalizedFlash(m_phaseFlashSeconds,
                                           kBasicDrillPhaseFlashSeconds);
        out.completionFlash01 = normalizedFlash(m_completeFlashSeconds,
                                                kBasicDrillCompleteFlashSeconds);
        out.spatialSymmetryQualified = m_lastSpatialSymmetryQualified;
        return out;
    }

    [[nodiscard]] BasicDrillSessionSummary summary(
        const BasicDrillPolicy& policy) const noexcept {
        BasicDrillSessionSummary out;
        out.available = true;
        out.focus = policy.focus;
        out.focusStrength01 = policy.strength01;
        out.completedDrills = m_completedDrills;
        out.targetActions = m_targetActions;
        out.defenseActions = m_defenseActions;
        out.targetCurriculumCredits = m_targetCurriculumCredits;
        out.defenseCurriculumCredits = m_defenseCurriculumCredits;
        out.adaptiveBonusCredits = m_adaptiveBonusCredits;
        out.spatialSymmetryQualifiedBlocks = m_spatialSymmetryQualifiedBlocks;
        out.finalPhase = m_phase;
        out.phaseTargetCredits = m_targetHits;
        out.phaseDefenseCredits = m_defenses;
        assignPhaseGoals(policy, out.phaseTargetGoal, out.phaseDefenseGoal);
        return out;
    }

private:
    struct AppliedCredits {
        std::uint32_t base = 0;
        std::uint32_t bonus = 0;
        [[nodiscard]] std::uint32_t total() const noexcept {
            // applyCredits() bounds both fields to the remaining phase goal,
            // so this addition cannot overflow and needs no dependency on the
            // enclosing helper declaration order.
            return base + bonus;
        }
    };

    static void saturatingAdd(std::uint32_t& value, std::uint32_t delta) noexcept {
        const std::uint32_t room = std::numeric_limits<std::uint32_t>::max() - value;
        value += std::min(delta, room);
    }

    [[nodiscard]] static std::uint32_t saturatingSum(std::uint32_t a,
                                                     std::uint32_t b) noexcept {
        const std::uint32_t room = std::numeric_limits<std::uint32_t>::max() - a;
        return a + std::min(b, room);
    }

    [[nodiscard]] static AppliedCredits applyCredits(
        std::uint32_t& progress,
        std::uint32_t goal,
        std::uint32_t baseCredits,
        std::uint32_t bonusCredits) noexcept {
        if (progress >= goal) return {};
        std::uint32_t room = goal - progress;
        AppliedCredits applied;
        applied.base = std::min(baseCredits, room);
        progress += applied.base;
        room -= applied.base;
        applied.bonus = std::min(bonusCredits, room);
        progress += applied.bonus;
        return applied;
    }

    [[nodiscard]] static float normalizedFlash(float remaining, float duration) noexcept {
        if (remaining <= 0.0f || duration <= 0.0f) return 0.0f;
        return std::clamp(remaining / duration, 0.0f, 1.0f);
    }

    void assignPhaseGoals(const BasicDrillPolicy& policy,
                          std::uint32_t& targetGoal,
                          std::uint32_t& defenseGoal) const noexcept {
        targetGoal = 0;
        defenseGoal = 0;
        switch (m_phase) {
            case BasicDrillPhase::Reach:
                targetGoal = policy.reachTargetGoal;
                break;
            case BasicDrillPhase::Defense:
                defenseGoal = policy.defenseGoal;
                break;
            case BasicDrillPhase::Mixed:
                targetGoal = policy.mixedTargetGoal;
                defenseGoal = policy.mixedDefenseGoal;
                break;
        }
    }

    void enterPhase(BasicDrillPhase phase) noexcept {
        m_phase = phase;
        m_targetHits = 0;
        m_defenses = 0;
        m_phaseFlashSeconds = kBasicDrillPhaseFlashSeconds;
    }

    [[nodiscard]] BasicDrillObservation completeMixedIfReady(
        const BasicDrillPolicy& policy) noexcept {
        if (m_phase != BasicDrillPhase::Mixed ||
            m_targetHits < policy.mixedTargetGoal ||
            m_defenses < policy.mixedDefenseGoal) {
            return {};
        }
        saturatingAdd(m_completedDrills, 1);
        m_phase = BasicDrillPhase::Reach;
        m_targetHits = 0;
        m_defenses = 0;
        m_phaseFlashSeconds = 0.0f;
        m_completeFlashSeconds = kBasicDrillCompleteFlashSeconds;
        return {.phaseChanged = true, .drillCompleted = true};
    }

    BasicDrillPhase m_phase = BasicDrillPhase::Reach;
    std::uint32_t m_targetHits = 0;
    std::uint32_t m_defenses = 0;
    std::uint32_t m_completedDrills = 0;
    float m_phaseFlashSeconds = 0.0f;
    float m_completeFlashSeconds = 0.0f;
    float m_smoothCreditCarry = 0.0f;
    float m_symmetryCreditCarry = 0.0f;

    std::uint32_t m_targetActions = 0;
    std::uint32_t m_defenseActions = 0;
    std::uint32_t m_targetCurriculumCredits = 0;
    std::uint32_t m_defenseCurriculumCredits = 0;
    std::uint32_t m_adaptiveBonusCredits = 0;
    std::uint32_t m_spatialSymmetryQualifiedBlocks = 0;
    bool m_lastSpatialSymmetryQualified = false;
};

}  // namespace mdojo
