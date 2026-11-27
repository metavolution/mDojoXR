#pragma once

// One resolved finite drill objective for an app run. Keeping this separate
// from GameSystem means operator-selected stopping goals can feed HUD and
// review context without becoming gameplay or recorder authority.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace mdojo {

enum class RunObjectiveKind {
    None,
    Score,
    WellnessCycles,
};

struct RunObjective {
    RunObjectiveKind kind = RunObjectiveKind::None;
    uint32_t goal = 0;

    // A malformed or future enum value must never turn into a made-up score
    // objective in the HUD or review context. The resolved app policy only
    // creates the two known kinds, but this keeps the value safe at every
    // presentation boundary too.
    constexpr bool hasKnownKind() const {
        return kind == RunObjectiveKind::Score || kind == RunObjectiveKind::WellnessCycles;
    }
    constexpr bool active() const { return hasKnownKind() && goal > 0; }
    constexpr bool usesWellnessProgress() const {
        return kind == RunObjectiveKind::WellnessCycles;
    }
    const char* contextName() const {
        switch (kind) {
            case RunObjectiveKind::Score: return "score";
            case RunObjectiveKind::WellnessCycles: return "cycles";
            case RunObjectiveKind::None: return "none";
        }
        return "none";
    }
    const char* hudLabel() const {
        return kind == RunObjectiveKind::WellnessCycles ? "FLOW" : "SCORE";
    }
};

// Keep the app-owned objective projection in the same small policy module as
// objective resolution. GameSystem remains the authority for score and holds;
// the composition root merely supplies its already-derived values to choose
// the matching one for presentation.
constexpr uint32_t runObjectiveProgress(const RunObjective& objective,
                                        uint32_t score,
                                        uint32_t holdsCompleted) {
    return objective.usesWellnessProgress() ? holdsCompleted : score;
}

// Formats the optional HUD-only session countdown/objective line without
// allocating. A valid empty line means neither a source-time limit nor a
// resolved objective is active. This deliberately takes primitive snapshot
// values, so it cannot give app policy a dependency on gameplay internals.
inline bool formatRunSessionProgress(int sessionSeconds,
                                     const RunObjective& objective,
                                     uint32_t objectiveProgress,
                                     double simulationTimeSeconds,
                                     char* out, std::size_t outSize) {
    if (out == nullptr || outSize == 0) return false;
    out[0] = '\0';
    if (sessionSeconds <= 0 && !objective.active()) return true;

    if (sessionSeconds > 0) {
        const int elapsedSeconds = simulationTimeSeconds >= static_cast<double>(sessionSeconds)
            ? sessionSeconds
            : static_cast<int>(std::max(0.0, simulationTimeSeconds));
        const int remainingSeconds = sessionSeconds - elapsedSeconds;
        const int written = objective.active()
            ? std::snprintf(out, outSize, "SESSION %02d:%02d | %s %u/%u",
                            remainingSeconds / 60, remainingSeconds % 60,
                            objective.hudLabel(), objectiveProgress, objective.goal)
            : std::snprintf(out, outSize, "SESSION %02d:%02d LEFT",
                            remainingSeconds / 60, remainingSeconds % 60);
        return written >= 0 && static_cast<std::size_t>(written) < outSize;
    }

    const int written = std::snprintf(out, outSize, "%s %u/%u", objective.hudLabel(),
                                      objectiveProgress, objective.goal);
    return written >= 0 && static_cast<std::size_t>(written) < outSize;
}

}  // namespace mdojo
