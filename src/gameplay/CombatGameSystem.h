#pragma once

// CombatGameSystem owns the combat-only substrate shared by Basic and campaign
// modes. GameSystem deliberately stays usable by Wellness: shared saber, flow,
// movement, and tuning do not imply drones, bolts, or combat audio cues.

#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <limits>

#include "gameplay/GameSystem.h"
#include "gameplay/combat/CombatArena.h"

namespace mdojo {

inline CombatArena::Input buildCombatInput(const SaberController& saber,
                                           const TrackingFrame& tracking,
                                           double appTime, float dt) {
    CombatArena::Input in;
    in.head = posePosition(tracking.headsetPose);
    in.headTracked = tracking.headsetTracked != 0;
    in.saber = saber.segment();
    in.previousSaber = saber.previousSegment();
    in.saberValid = saber.valid();
    in.saberSweepValid = saber.sweepValid();
    in.saberImpactMotion = saber.impactMotion();
    in.saberImpactMotionProvided = true;
    in.saberContactMode = saber.contactMode();
    in.deflectRadius = saber.deflectRadius();
    // Explicit desktop RMB arcade assistance. Persisted source + grip makes
    // replay deterministic; XR grip retains its ordinary physical contact rules.
    // This requested assist stays active even if the energy display drains.
    in.desktopAutoDeflect = tracking.sourceKind == static_cast<uint8_t>(TrackingSourceKind::Desktop) &&
        tracking.headsetTracked && tracking.rightControllerTracked &&
        tracking.rightController.grip > 0.5f && saber.valid();
    in.appTime = appTime;
    in.dt = dt;
    return in;
}

inline void applyOffHandGuard(CombatArena::Input& in, const TrackingFrame& tracking) {
    if (!tracking.leftControllerTracked) return;
    in.offHandGuardPosition = posePosition(tracking.leftControllerPose);
    in.offHandGuardActive = offHandEngaged(tracking);
}

inline HudModel makeCombatHud(float health, float maxHealth, float energy, float maxEnergy,
                              uint32_t score, uint32_t combo, uint32_t bestCombo,
                              const CombatArena& arena, float playerHitFlash01,
                              MovementPromptId prompt, uint32_t focusBonusPoints) {
    HudModel h;
    h.health = health;
    h.maxHealth = maxHealth;
    h.energy = energy;
    h.maxEnergy = maxEnergy;
    h.score = score;
    h.combo = combo;
    h.bestCombo = bestCombo;
    h.deflections = arena.deflections();
    h.hitsTaken = arena.hitsTaken();
    h.offHandBlocks = arena.offHandBlocks();
    h.focusBonusPoints = focusBonusPoints;
    h.playerHitFlash01 = playerHitFlash01;
    std::snprintf(h.movementPrompt, sizeof(h.movementPrompt), "%s", movementPromptText(prompt));
    return h;
}

inline SessionSummary makeCombatSummary(const char* mode, const char* stage, uint32_t score,
                                        const CombatArena& arena, uint32_t bestCombo,
                                        float hullRemaining, uint32_t focusBonusPoints) {
    SessionSummary s;
    std::snprintf(s.mode, sizeof(s.mode), "%s", mode);
    std::snprintf(s.stage, sizeof(s.stage), "%s", stage);
    s.score = score;
    s.deflections = arena.deflections();
    s.dronesDestroyed = arena.kills();
    s.modeledCutKills = arena.modeledCutKills();
    s.hitsTaken = arena.hitsTaken();
    s.offHandBlocks = arena.offHandBlocks();
    s.bestCombo = bestCombo;
    s.focusBonusPoints = focusBonusPoints;
    s.attackExposure = arena.attackExposure();
    s.hullRemaining = hullRemaining;
    return s;
}

inline uint32_t symmetryFocusBlockBonus(int offHandBlocks, float symmetryEmphasis) {
    if (offHandBlocks <= 0) return 0;
    constexpr float kMaxBonusPerBlock = 1.0f;
    const float emphasis = std::clamp(symmetryEmphasis, 0.0f, 1.0f);
    return static_cast<uint32_t>(
        static_cast<float>(offHandBlocks) * kMaxBonusPerBlock * emphasis + 0.5f);
}

class CombatGameSystem : public GameSystem {
public:
    const CombatArena* combatArena() const override { return &m_arena; }
    const CombatArena& arena() const { return m_arena; }

protected:
    void recordFocusBonus(uint32_t points) {
        const uint32_t room = std::numeric_limits<uint32_t>::max() - m_focusBonusPoints;
        m_focusBonusPoints += points > room ? room : points;
    }
    uint32_t focusBonusPoints() const { return m_focusBonusPoints; }

    CombatArena m_arena;

private:
    uint32_t m_focusBonusPoints = 0;
};

}  // namespace mdojo
