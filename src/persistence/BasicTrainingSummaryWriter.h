#pragma once

// Downstream bounded formatting. Small reusable chunks avoid placing a large
// eight-block JSON scratch array on the Quest native stack. Strings allocate
// only during finalization, never on the gameplay path.
#include <string>
#include "gameplay/BasicTrainingState.h"
#include "persistence/BoundedFormat.h"

namespace mdojo {

[[nodiscard]] inline std::string basicTrainingSummaryJson(
    const BasicTrainingSummary& s, bool& ok) {
    ok = false;
    if (s.blockCount > kBasicTrainingMaxBlocks ||
        static_cast<unsigned>(s.lastRequest) > static_cast<unsigned>(BasicTrainingRequest::HistoryFull) ||
        (!s.available && (s.blockCount != 0 || s.pending)) ||
        !validBasicResearchPolicy(s.researchPolicy) ||
        !validBasicTrainingPolicy(s.pendingPolicy) ||
        !basicExerciseAvailable(s.pendingPolicy.exercise, s.researchPolicy)) return {};
    char chunk[1024];
    if (!formatInto(chunk, sizeof(chunk),
        "{\"available\":%s,\"policy\":\"%s\",\"researchPolicy\":\"%s\",\"blockCapacity\":%u,"
        "\"blockCount\":%u,\"rejectedRequests\":%u,\"pending\":%s,"
        "\"lastRequest\":\"%s\",\"pendingPolicy\":{\"exercise\":\"%s\","
        "\"coverageDegrees\":%u,\"centerAzimuthDegrees\":%.9g,\"encounterSeed\":%u},"
        "\"blocks\":[",
        s.available ? "true" : "false", kBasicTrainingPolicyName,
        basicResearchPolicyName(s.researchPolicy),
        static_cast<unsigned>(kBasicTrainingMaxBlocks), s.blockCount, s.rejectedRequests,
        s.pending ? "true" : "false", basicTrainingRequestName(s.lastRequest),
        basicExerciseName(s.pendingPolicy.exercise), static_cast<unsigned>(s.pendingPolicy.coverage),
        static_cast<double>(s.pendingPolicy.centerAzimuthDegrees), s.pendingPolicy.encounterSeed)) return {};
    std::string result(chunk);
    std::uint32_t previousStep = 0;
    double previousSourceSeconds = 0.0;
    for (std::uint32_t i = 0; i < s.blockCount; ++i) {
        const auto& b = s.blocks[i];
        if (!validBasicTrainingPolicy(b.policy) ||
            !basicExerciseAvailable(b.policy.exercise, s.researchPolicy) ||
            b.firstStep <= previousStep || b.lastStep < b.firstStep ||
            !std::isfinite(b.firstSourceSeconds) || !std::isfinite(b.lastSourceSeconds) ||
            b.firstSourceSeconds < previousSourceSeconds || b.lastSourceSeconds < b.firstSourceSeconds ||
            !std::isfinite(b.activeRulesSeconds) || b.activeRulesSeconds < 0.0) return {};
        // Do not serialize an impossible legacy-contact block containing a
        // modeled arcade cut. The reader enforces this as well, but direct
        // headless callers must not be able to publish it through the writer.
        if (b.policy.exercise == BasicExercise::Deflection && b.counts.modeledCutKills != 0)
            return {};
        if (!formatInto(chunk, sizeof(chunk),
            "%s{\"exercise\":\"%s\",\"contactPolicy\":\"%s\","
            "\"modeledCutRule\":\"%s\",\"coverageDegrees\":%u,"
            "\"centerAzimuthDegrees\":%.9g,\"encounterSeed\":%u,"
            "\"firstStep\":%u,\"lastStep\":%u,\"firstFrame\":%llu,\"lastFrame\":%llu,"
            "\"firstSourceSeconds\":%.9g,\"lastSourceSeconds\":%.9g,\"activeRulesSeconds\":%.9g,"
            "\"targetHits\":%u,\"deflections\":%u,\"offHandBlocks\":%u,"
            "\"returnedDroneHits\":%u,\"playerHits\":%u,\"modeledCutKills\":%u}",
            i ? "," : "", basicExerciseName(b.policy.exercise),
            basicExerciseCollisionName(b.policy.exercise, s.researchPolicy),
            basicExerciseCutRuleName(b.policy.exercise, s.researchPolicy),
            static_cast<unsigned>(b.policy.coverage), static_cast<double>(b.policy.centerAzimuthDegrees),
            b.policy.encounterSeed, b.firstStep, b.lastStep,
            static_cast<unsigned long long>(b.firstFrame), static_cast<unsigned long long>(b.lastFrame),
            b.firstSourceSeconds, b.lastSourceSeconds, b.activeRulesSeconds,
            b.counts.targetHits, b.counts.deflections, b.counts.offHandBlocks,
            b.counts.returnedDroneHits, b.counts.playerHits, b.counts.modeledCutKills)) return {};
        result += chunk;
        previousStep = b.lastStep;
        previousSourceSeconds = b.lastSourceSeconds;
    }
    result += "]}";
    ok = true;
    return result;
}
} // namespace mdojo
