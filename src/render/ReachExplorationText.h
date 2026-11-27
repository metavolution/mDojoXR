#pragma once

#include <cstddef>
#include <cstdio>

#include "movement/ReachExplorationModel.h"
#include "render/ReachExplorationHint.h"
#include "render/MixedDrillGuidance.h"
#include "session/SessionReadView.h"

namespace mdojo {

// Both hosts use the same quiet Basic eligibility. This chooses presentation
// space only; it never pauses observation or changes training policy.
[[nodiscard]] inline bool basicQuietGuidanceAllowed(
    const SessionReadView& session) noexcept {
    if (!session.basicDrill.available || !session.basicPlayer.available ||
        session.runComplete ||
        session.basicPlayer.recovering || session.basicPlayer.interactionPaused ||
        session.basicDrill.completionFlash01 > 0.0f ||
        session.basicDrill.phaseFlash01 > 0.0f ||
        session.basicDrill.focusStrength01 > 0.0f ||
        (session.hud.maxHealth > 0.0f && session.hud.health <= 0.25f * session.hud.maxHealth) ||
        (session.hud.maxEnergy > 0.0f && session.hud.energy <= 0.15f * session.hud.maxEnergy) ||
        session.movementPrompt != MovementPromptId::None ||
        session.combat.incomingBolts != 0 || session.combat.chargingMarksmen != 0 ||
        session.combat.returningBolts != 0 || session.combat.revvingBuzzsaws != 0 ||
        session.combat.dashingBuzzsaws != 0 || session.combat.ungradedMeleeStops != 0 ||
        session.combat.modeledArcadeCutFlashes != 0)
        return false;
    return true;
}

// Frame-scoped, read-only projections. The exploration pointer borrows the
// completed session view; the optional hint points to a static string.
struct BasicQuietGuidance {
    const ReachExplorationModel* exploration = nullptr;
    const char* finalCreditHint = nullptr;
};

[[nodiscard]] inline BasicQuietGuidance resolveBasicQuietGuidance(
    const SessionReadView& session) noexcept {
    BasicQuietGuidance result;
    if (!basicQuietGuidanceAllowed(session)) return result;
    if (session.basicDrill.phase != BasicDrillPhase::Defense)
        result.exploration = &session.reachExploration;
    if (session.saberValid && mixedDrillGuidanceAllowed(session.basicTraining))
        result.finalCreditHint = basicDrillFinalCreditHint(session.basicDrill);
    return result;
}

// The exploration pointer borrows the input view. A temporary view would
// expire immediately after this call and leave the returned pointer dangling.
BasicQuietGuidance resolveBasicQuietGuidance(SessionReadView&&) = delete;
BasicQuietGuidance resolveBasicQuietGuidance(const SessionReadView&&) = delete;

[[nodiscard]] inline const ReachExplorationModel* basicReachExploration(
    const SessionReadView& session) noexcept {
    return resolveBasicQuietGuidance(session).exploration;
}

const ReachExplorationModel* basicReachExploration(SessionReadView&&) = delete;
const ReachExplorationModel* basicReachExploration(const SessionReadView&&) = delete;

[[nodiscard]] inline const char* basicQuietFinalCreditHint(
    const SessionReadView& session) noexcept {
    return resolveBasicQuietGuidance(session).finalCreditHint;
}

// Shared bounded ASCII for both hosts. This reports spatial observation,
// not a technique grade, score, calibration reference or curriculum reward.
[[nodiscard]] inline bool formatReachExploration(
    const ReachExplorationModel& model, char* text, std::size_t capacity,
    bool reviewOnly = false) noexcept {
    if (text == nullptr || capacity == 0) return false;
    text[0] = '\0';
    const char* source = model.sourceLabel();
    if (!model.available || !model.ready || source == nullptr) return false;
    const char* prefix = reviewOnly ? "REVIEW " : "";
    int written;
    if (model.complete()) {
        written = std::snprintf(text, capacity, "%s%s REACH MAP COMPLETE 20/20", prefix, source);
    } else {
        const auto area = nextReachExplorationArea(model);
        if (!area) return false;
        constexpr const char* bands[] = {"LOW", "MID", "HIGH", "OVERHEAD"};
        constexpr const char* sectors[] = {"LEFT", "FRONT LEFT", "FRONT", "FRONT RIGHT", "RIGHT"};
        written = std::snprintf(text, capacity, "%s%s REACH %d/20 | OPEN %s %s",
                                prefix, source, model.coveredCells(), bands[area->band],
                                sectors[area->sectorSlot]);
    }
    if (written < 0 || static_cast<std::size_t>(written) >= capacity) {
        text[0] = '\0';
        return false;
    }
    return true;
}

}  // namespace mdojo
