#pragma once

// Achievements sidecar — the third truth-capture summary type, alongside
// CombatSummaryWriter.h and MovementSummaryWriter.h. Serialises an
// AchievementSet (persistence/SessionAchievements.h) to a small JSON
// document (schema mdojoxr.achievements.v1) written next to the .mdojoxr
// recording, or to the session dir when not recording.
//
// Same hand-rolled-JSON approach as its two siblings, on purpose: no JSON
// dependency, fixed-shape-enough output, header-only and Vulkan-free so
// tests validate the document headless.
//
// `recordingSessionId` is recorder-owned provenance, forwarded only by the
// end-of-run boundary. It binds this derived set to one raw recording without
// making achievement evaluation depend on persistence.

#include <cstdint>
#include <cstdio>
#include <string>

#include "persistence/SessionAchievements.h"
#include "persistence/SessionArtifactSchemas.h"
#include "persistence/SidecarFile.h"

namespace mdojo {

inline std::string achievementsJson(const AchievementSet& set,
                                    uint64_t recordingSessionId = 0) {
    std::string json;
    json.reserve(112 + set.count * 96);
    json += "{\n";
    json += "  \"schema\": \"";
    json += kAchievementsSchema;
    json += "\",\n";
    json += "  \"recordingSessionId\": " + std::to_string(recordingSessionId) + ",\n";
    json += "  \"count\": " + std::to_string(set.count) + ",\n";
    json += "  \"unlocked\": [\n";
    for (std::size_t i = 0; i < set.count; ++i) {
        char line[160];
        std::snprintf(line, sizeof(line),
            "    { \"id\": \"%s\", \"label\": \"%s\" }%s\n",
            achievementSlug(set.ids[i]), achievementLabel(set.ids[i]),
            (i + 1 < set.count) ? "," : "");
        json += line;
    }
    json += "  ]\n";
    json += "}\n";
    return json;
}

inline bool writeAchievements(const std::string& path, const AchievementSet& set,
                              uint64_t recordingSessionId = 0) {
    return writeSidecarText(path, achievementsJson(set, recordingSessionId));
}

}  // namespace mdojo
