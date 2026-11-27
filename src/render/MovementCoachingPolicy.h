#pragma once

#include "session/SessionReadView.h"

namespace mdojo {

// One presentation admission rule for HUD, sound and world-space coaching.
// Raw analytics remain in SessionReadView: a quiet exercise/recovery interval
// withdraws the invitation to move, not the observations that produced it.
[[nodiscard]] inline bool movementCoachingAllowed(const SessionReadView& session) noexcept {
    if (session.runComplete) return false;
    if (session.basicPlayer.available &&
        (session.basicPlayer.recovering || session.basicPlayer.interactionPaused))
        return false;
    if (session.flowProgress.available &&
        (session.flowProgress.complete || session.flowProgress.holding ||
         session.flowProgress.waitingForOffHand))
        return false;
    return true;
}

[[nodiscard]] inline MovementPromptId movementCoachingPrompt(
    const SessionReadView& session) noexcept {
    return movementCoachingAllowed(session) ? session.movementPrompt : MovementPromptId::None;
}

[[nodiscard]] inline HudModel movementCoachingHudModel(const SessionReadView& session) noexcept {
    HudModel hud = session.hudModel();
    if (!movementCoachingAllowed(session)) hud.movementPrompt[0] = '\0';
    return hud;
}

} // namespace mdojo
