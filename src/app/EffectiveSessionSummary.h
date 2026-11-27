#pragma once

// Startup-only operator summary. This records resolved process policy without
// becoming tracking, gameplay, renderer, or persistence authority.

#include <cstddef>
#include <cstdint>
#include <cstdio>

#include "app/RecordingPolicy.h"

namespace mdojo {

enum class EffectiveSessionMode {
    Basic,
    MetaImmortal,
    Wellness,
};

enum class EffectiveRecordingState {
    Active,
    Disabled,
    Unavailable,
};

struct EffectiveSessionSummaryInput {
    const char* source = "mock-saber";
    EffectiveSessionMode mode = EffectiveSessionMode::Basic;
    EffectiveRecordingState recording = EffectiveRecordingState::Disabled;
    RecordingPolicy recordingPolicy = RecordingPolicy::BestEffort;
    int sessionSeconds = 0;
    const char* objective = "none";
    uint32_t objectiveGoal = 0;
    const char* level = "1";
    const char* requestedDesktopQuality = "default";
    const char* effectiveDesktopQuality = "high";
    const char* roomAsset = "unknown";
    const char* saberAsset = "unknown";
};

inline const char* effectiveRecordingStateName(EffectiveRecordingState state) {
    switch (state) {
        case EffectiveRecordingState::Active: return "active";
        case EffectiveRecordingState::Disabled: return "disabled";
        case EffectiveRecordingState::Unavailable: return "unavailable";
    }
    return "unknown";
}

// Format one bounded, post-resolution line. The caller supplies fixed storage
// so this stays out of the render hot path and has no persistence side effect.
inline bool formatEffectiveSessionSummary(const EffectiveSessionSummaryInput& in,
                                          char* out, std::size_t outSize) {
    if (out == nullptr || outSize == 0) return false;

    char objectiveStorage[32] = {};
    const bool hasObjective = in.objective != nullptr && in.objective[0] != '\0' &&
                              in.objectiveGoal > 0;
    if (hasObjective) {
        std::snprintf(objectiveStorage, sizeof(objectiveStorage), "%s=%u",
                      in.objective, in.objectiveGoal);
    }

    char modeStorage[48] = {};
    const char* mode = "basic";
    if (in.mode == EffectiveSessionMode::Wellness) {
        mode = "wellness";
    } else if (in.mode == EffectiveSessionMode::MetaImmortal) {
        std::snprintf(modeStorage, sizeof(modeStorage), "campaign(level=%s)",
                      in.level == nullptr ? "1" : in.level);
        mode = modeStorage;
    }

    char timeStorage[32] = "unbounded";
    if (in.sessionSeconds > 0) {
        std::snprintf(timeStorage, sizeof(timeStorage), "limit=%ds", in.sessionSeconds);
    }

    const char* source = in.source != nullptr && in.source[0] != '\0' ? in.source : "unknown";
    const char* roomAsset = in.roomAsset != nullptr && in.roomAsset[0] != '\0'
        ? in.roomAsset : "unknown";
    const char* saberAsset = in.saberAsset != nullptr && in.saberAsset[0] != '\0'
        ? in.saberAsset : "unknown";
    const char* requestedQuality =
        in.requestedDesktopQuality != nullptr && in.requestedDesktopQuality[0] != '\0'
            ? in.requestedDesktopQuality : "default";
    const char* effectiveQuality =
        in.effectiveDesktopQuality != nullptr && in.effectiveDesktopQuality[0] != '\0'
            ? in.effectiveDesktopQuality : "standard";
    const int written = std::snprintf(
        out, outSize,
        "[mdojoxr] session: source=%s mode=%s recording=%s/%s objective=%s source-time=%s "
        "quality=%s->%s scene-room=%s scene-saber=%s",
        source, mode,
        recordingPolicyName(in.recordingPolicy), effectiveRecordingStateName(in.recording),
        hasObjective ? objectiveStorage : "none", timeStorage,
        requestedQuality, effectiveQuality, roomAsset, saberAsset);
    return written >= 0 && static_cast<std::size_t>(written) < outSize;
}

}  // namespace mdojo
