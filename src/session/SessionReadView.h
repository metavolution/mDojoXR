#pragma once

// Frame-scoped, presentation-facing output from one completed gameplay step.
// Every completed step publishes the same complete read model on every host;
// host UI policy decides whether to draw the HUD, never whether the domain
// transaction computes a different observable state.
// It deliberately borrows target and cue storage from the selected mode and,
// when present, combat storage. Consume it before the next GameSystem::update(),
// which may mutate or replace that storage. Audio converts cues to value
// PlayRequests immediately.

#include <cstdint>
#include <span>

#include "gameplay/GameSystem.h"
#include "gameplay/combat/CombatArena.h"

namespace mdojo {

struct CombatReadView {
    bool available = false;
    const AttackExposureSummary* attackExposure = nullptr; // borrowed until next update
    std::span<const Drone> drones;
    std::span<const Bolt> bolts;
    std::span<const PresentationCue> cues;

    // Presentation-facing threat summary derived from the same completed
    // CombatArena state. These counts are not another AI/gameplay authority;
    // they let headset UI describe what the player can already see/hear.
    uint32_t aliveDrones = 0;
    uint32_t chargingMarksmen = 0;
    uint32_t incomingBolts = 0;
    uint32_t returningBolts = 0;
    uint32_t revvingBuzzsaws = 0;
    uint32_t dashingBuzzsaws = 0;
    uint32_t ungradedMeleeStops = 0;
    uint32_t modeledArcadeCutFlashes = 0;
};

struct SessionReadView {
    glm::mat4 worldFromTracking{1.0f};
    SaberSegment saber;
    bool saberValid = false;
    MovementPromptId movementPrompt = MovementPromptId::None;
    // Player-world projection; raw analytics grid identity is retained inside.
    ReachFocusHint reachFocus;
    ReachExplorationModel reachExploration;
    const Target* practiceTarget = nullptr;
    std::span<const Target> practiceTargets;
    float targetFlash01 = 0.0f;
    float targetGuidancePhase01 = 0.0f;
    PracticeRoundModel practiceRound{};
    BasicPlayerModel basicPlayer{};
    BasicDrillModel basicDrill{};
    BasicTrainingModel basicTraining{};
    FlowProgressModel flowProgress{};
    std::span<const PresentationCue> presentationCues;
    HudModel hud{};
    CombatReadView combat;
    bool runComplete = false;

    const HudModel& hudModel() const noexcept { return hud; }

    // Presentation sees one ordered cue stream even though ownership remains
    // deliberately split: a mode owns its own milestones and CombatArena owns
    // combat tells. This avoids an allocation/merge on the frame hot path and
    // prevents app hosts from learning the internal producer layout.
    //
    // Mode cues precede arena cues to preserve the established DojoApp order.
    template <class CueConsumer>
    void forEachPresentationCue(CueConsumer&& consume) const {
        for (const PresentationCue& cue : presentationCues) consume(cue);
        for (const PresentationCue& cue : combat.cues) consume(cue);
    }
};

inline SessionReadView makeSessionReadView(const GameSystem& game) {
    SessionReadView view;
    view.worldFromTracking = game.worldFromTracking();
    view.saber = game.saber();
    view.saberValid = game.saberValid();
    view.movementPrompt = game.movementPrompt();
    view.reachFocus = game.reachFocusHint();
    view.reachExploration = game.reachExploration();
    view.practiceTarget = game.practiceTarget();
    view.practiceTargets = game.practiceTargets();
    view.targetFlash01 = game.targetFlash01();
    view.targetGuidancePhase01 = game.targetGuidancePhase01();
    view.practiceRound = game.practiceRound();
    view.basicPlayer = game.basicPlayer();
    view.basicDrill = game.basicDrill();
    view.basicTraining = game.basicTraining();
    view.flowProgress = game.flowProgress();
    view.presentationCues = game.presentationCues();
    view.runComplete = game.runComplete();
    view.hud = game.hud();

    if (const CombatArena* arena = game.combatArena()) {
        view.combat.available = true;
        view.combat.attackExposure = &arena->attackExposure();
        view.combat.drones = arena->drones();
        view.combat.bolts = arena->bolts();
        view.combat.cues = arena->cues();
        for (const Drone& drone : view.combat.drones) {
            if (!drone.alive) {
                if (drone.modeledCutColorSeconds > 0.0f)
                    ++view.combat.modeledArcadeCutFlashes;
                continue;
            }
            ++view.combat.aliveDrones;
            if (drone.variant == DroneVariant::Marksman &&
                drone.state == DroneState::Telegraph) {
                ++view.combat.chargingMarksmen;
            } else if (drone.variant == DroneVariant::Buzzsaw) {
                if (drone.state == DroneState::Telegraph)
                    ++view.combat.revvingBuzzsaws;
                if (drone.state == DroneState::Lunging)
                    ++view.combat.dashingBuzzsaws;
                if (drone.stoppedUngradedColorSeconds > 0.0f)
                    ++view.combat.ungradedMeleeStops;
            }
        }
        for (const Bolt& bolt : view.combat.bolts) {
            if (!bolt.active) continue;
            if (bolt.deflected) ++view.combat.returningBolts;
            else ++view.combat.incomingBolts;
        }
    }
    return view;
}

}  // namespace mdojo
