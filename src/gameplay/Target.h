#pragma once

// The dojo practice target: a single sphere the player cuts with the blade.
// Extracted from SimpleDojoMode so the render seam (DojoRenderState) and the
// GameSystem seam can depend on it without pulling in the whole game class.
// This is free-play (BasicGameSystem) content; the MeTaImmOrTaL combat levels
// do not use it.

#include <glm/glm.hpp>

namespace mdojo {

// The completed hit flash and its co-located presentation effects share this
// duration; downstream visuals must not guess when the target stops flashing.
inline constexpr float kPracticeTargetHitFlashSeconds = 0.25f;
// A respawn is immediately interactive; this controls only its visual arrival.
inline constexpr float kPracticeTargetArrivalSeconds = 0.35f;

struct Target {
    glm::vec3 position{0.0f};
    float     radius     = 0.12f;
    bool      alive      = true;
    float     respawnIn  = 0.0f;   // seconds until respawn when !alive
    float     hitFlash01 = 0.0f; // Completed per-target presentation fact.
    float     arrival01 = 0.0f; // Presentation-only countdown after Basic respawn.
};

}  // namespace mdojo
