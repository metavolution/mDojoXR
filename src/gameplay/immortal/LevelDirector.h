#pragma once

// LevelDirector — the MeTaImmOrTaL campaign brain.
//
// It seeds the shared CombatArena with a per-level roster, escalates the
// attack-token pacing over time (doc §4.3 overlapping tells), and advances the
// core progression:
//
//   LEVEL 1  Marksman  (purist deflection)  ──clear──▶
//   LEVEL 2  Buzzsaw   (purist intercept)   ──clear──▶
//   SURVIVAL           (endless mixed, until hull = 0)
//
// Purist levels clear on a survival-time gate; survival ends when the owning
// system reports depleted health. Deterministic: anchor placement is analytic
// (no RNG) and the arena owns the only LCG.

#include <cmath>
#include <cstdint>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

#include "gameplay/combat/CombatArena.h"
#include "gameplay/immortal/ImmortalLevel.h"
#include "movement/ReachCoverage.h"

namespace mdojo {

class LevelDirector {
public:
    static constexpr float kLevelDurationSeconds = 45.0f;

    explicit LevelDirector(ImmortalLevel start) : m_level(start) {}

    // Configure the arena on level entry. Call before arena.update(). The
    // optional reach hint (movement/ReachCoverage.h) rotates the whole drone
    // arc's centre toward the player's least-trained azimuth, so the campaign
    // trains reach the same way SimpleDojoMode's practice target does -- read
    // once, at level entry, so drones never teleport mid-level. A cold/invalid
    // hint (the norm at the first level's start) reproduces the authored
    // placement exactly.
    // reachBiasScale carries the cross-session reach emphasis (1 = authored, >1
    // leans the arc harder toward the starved azimuth when last session's
    // weakest pillar was reach — see gameplay/GameSystem.h SessionTuning). It
    // defaults to 1.0 so every existing caller keeps the authored placement.
    void prepare(CombatArena& arena, const ReachFocusHint& reachHint = {},
                 float reachBiasScale = 1.0f) {
        if (!m_needSetup) return;
        m_reachAzimuthShift = reachAzimuthShift(reachHint, reachBiasScale);
        setupLevel(arena);
        m_needSetup = false;
    }

    // Fold the frame's outcome, escalate pacing, and advance the campaign.
    // Call after arena.update().
    void advance(float dt, const CombatArena::Events& ev, float playerHealth,
                 CombatArena& arena) {
        m_levelTime += dt;
        m_kills += static_cast<uint32_t>(ev.deflectKills + ev.contactKills +
                                         ev.modeledCutKills);

        // Escalate: shrink the inter-attacker cooldown as the level runs, so
        // overlapping tells emerge naturally from the token system (§4.3).
        CombatArena::Config cfg = arena.config();
        cfg.tokenCooldown = tokenCooldownFor(m_level, m_levelTime);
        arena.setConfig(cfg);

        if (m_level == ImmortalLevel::Survival) {
            if (playerHealth <= 0.0f) m_gameOver = true;
            return;
        }

        if (m_levelTime >= kLevelDurationSeconds) {
            m_level = (m_level == ImmortalLevel::Marksman) ? ImmortalLevel::Buzzsaw
                                                           : ImmortalLevel::Survival;
            m_levelTime = 0.0f;
            ++m_stagesCleared;   // a purist stage was survived to completion
            m_needSetup = true;  // reconfigure the arena on the next prepare()
        }
    }

    ImmortalLevel level() const { return m_level; }
    bool     gameOver() const { return m_gameOver; }
    uint32_t kills() const { return m_kills; }
    float    levelTime() const { return m_levelTime; }
    uint32_t stagesCleared() const { return m_stagesCleared; }  // purist levels beaten

    const char* levelName() const {
        switch (m_level) {
            case ImmortalLevel::Marksman: return "LEVEL 1  MARKSMAN";
            case ImmortalLevel::Buzzsaw:  return "LEVEL 2  BUZZSAW";
            case ImmortalLevel::Survival: return "SURVIVAL";
        }
        return "";
    }

private:
    static constexpr float kRingRadius = 3.0f;   // aerial marksman ring
    static constexpr float kRingHeight = 1.7f;
    static constexpr float kLaneRadius = 2.0f;   // closer melee lane (buzzsaw)
    static constexpr float kLaneHeight = 1.4f;

    // Adaptive placement (the campaign's counterpart to SimpleDojoMode's
    // reach-warp): rotate the drone arc's centre toward the under-trained
    // reach azimuth. Difficulty-invariant -- only the arc centre moves; drone
    // count, ring radius/height and token pacing are untouched. Set
    // kReachBiasStrength to 0 to disable adaptive placement entirely. The
    // shift is clamped so the rotated 270deg arc never reaches the rear
    // hemisphere (a marksman anchor already sits at 0.75pi; +0.10pi keeps the
    // worst case at 0.85pi, still comfortably in front of behind).
    static constexpr float kReachBiasStrength = 0.35f;
    static constexpr float kMaxReachShiftRad  = 0.10f * glm::pi<float>();

    // Least-trained reach direction -> a bounded arc rotation. 0 while the
    // hint is cold (early in a run) so authored placement is reproduced until
    // real reach data exists; ramps in with the hint's confidence. Sign
    // matches addRing's convention (atan2(x, -z): 0 = front, + = the player's
    // right), so the arc leans toward the direction the coverage grid found
    // starved.
    static float reachAzimuthShift(const ReachFocusHint& hint, float reachBiasScale = 1.0f) {
        // Same shared trust gate the target-warp uses (movement/ReachCoverage.h):
        // 0 when the hint is cold/disabled, else strength * confidence. Only the
        // scalar is shared — the arc rotation below stays this director's own.
        // reachBiasScale folds in the cross-session emphasis before gating, so a
        // reach-focused carry-over strengthens the shift and the max-shift clamp
        // still fences it out of the rear hemisphere.
        const float bias = reachBiasFactor(hint, kReachBiasStrength * reachBiasScale);
        if (bias <= 0.0f) return 0.0f;
        const float targetAzimuth = std::atan2(hint.direction.x, -hint.direction.z);
        return glm::clamp(bias * targetAzimuth, -kMaxReachShiftRad, kMaxReachShiftRad);
    }

    void setupLevel(CombatArena& arena) {
        arena.reset();

        CombatArena::Config cfg;
        cfg.autoRespawn    = true;
        cfg.useAttackToken = true;
        cfg.tokenCooldown  = tokenCooldownFor(m_level, 0.0f);
        arena.setConfig(cfg);

        switch (m_level) {
            case ImmortalLevel::Marksman:
                addRing(arena, DroneVariant::Marksman, 4, kRingRadius, kRingHeight, 0.0f);
                break;
            case ImmortalLevel::Buzzsaw:
                addRing(arena, DroneVariant::Buzzsaw, 4, kLaneRadius, kLaneHeight, 0.0f);
                break;
            case ImmortalLevel::Survival:
                addRing(arena, DroneVariant::Marksman, 3, kRingRadius, kRingHeight, 0.0f);
                addRing(arena, DroneVariant::Buzzsaw, 3, kLaneRadius, kLaneHeight, 0.5f);
                break;
        }
    }

    // Early: clean one-at-a-time attacks. Late: razor-thin overlapping tells.
    static float tokenCooldownFor(ImmortalLevel lvl, float levelTime) {
        const float base   = (lvl == ImmortalLevel::Buzzsaw) ? 0.9f : 1.0f;
        const float floorC  = (lvl == ImmortalLevel::Survival) ? 0.15f : 0.3f;
        const float span   = (lvl == ImmortalLevel::Survival) ? 60.0f : kLevelDurationSeconds;
        const float p      = glm::clamp(levelTime / span, 0.0f, 1.0f);
        return glm::mix(base, floorC, p);
    }

    // Distribute `count` anchors over a forward-biased ~270° arc (favouring the
    // elevated forward quadrants, per §1.2) rather than a blind full circle.
    void addRing(CombatArena& arena, DroneVariant variant, int count,
                 float radius, float height, float phaseBias) {
        for (int i = 0; i < count; ++i) {
            const float frac = (count > 1) ? float(i) / float(count - 1) : 0.5f;
            // Authored 270deg spread, its centre rotated toward the starved
            // reach azimuth (0 when no reach hint -> unchanged placement).
            const float ang = glm::mix(-0.75f * glm::pi<float>(),
                                       0.75f * glm::pi<float>(), frac)
                              + m_reachAzimuthShift;
            const glm::vec3 anchor(std::sin(ang) * radius,
                                   height,
                                   -std::cos(ang) * radius);
            arena.addDrone(variant, anchor, phaseBias + float(i) * 1.3f);
        }
    }

    ImmortalLevel m_level;
    float    m_reachAzimuthShift = 0.0f;  // arc-centre rotation from the reach hint
    bool     m_needSetup = true;
    bool     m_gameOver  = false;
    float    m_levelTime = 0.0f;
    uint32_t m_kills     = 0;
    uint32_t m_stagesCleared = 0;
};

}  // namespace mdojo
