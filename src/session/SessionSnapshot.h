#pragma once

// One stamped domain snapshot shared by live achievements, final persistence,
// grading, and app-owned progress formatting. Gameplay owns its model values;
// the session boundary supplies frame/time provenance once.

#include <cstdint>

#include "gameplay/GameSystem.h"

namespace mdojo {

struct SessionSnapshot {
    SessionSummary combat;
    MovementSummary movement;
};

inline SessionSnapshot captureSessionSnapshot(const GameSystem& game,
                                              uint32_t frames,
                                              double durationSeconds) {
    SessionSnapshot snapshot;
    snapshot.combat = game.summary();
    snapshot.combat.frames = frames;
    snapshot.combat.durationSeconds = durationSeconds;
    snapshot.movement = game.movementSummary();
    snapshot.movement.frames = frames;
    snapshot.movement.durationSeconds = durationSeconds;
    return snapshot;
}

}  // namespace mdojo
