#pragma once

// Gameplay summary sidecar — the truth-capture counterpart to the movement
// report (tools/report_session.py). Serialises a SessionSummary to a small JSON
// document (schema mdojoxr.combatSummary.v9) written next to the .mdojoxr
// recording, or to the session dir when not recording, so a run's gameplay
// outcome survives into report/review without re-simulating.
//
// v5 adds block/continuity attribution and sampled bearings. v4 added attack identity/exposure receipts. v3 added bounded ordered exercise receipts. v2 added the Basic soft curriculum. It keeps
// physical actions, applied curriculum credits, and adaptive bonus credits
// separate so review can explain training cadence without mistaking derived
// curriculum credit for raw controller evidence or score.
//
// Hand-rolled JSON on purpose: mDojoXR carries no JSON dependency and the shape
// is fixed and bounded. The mode/stage/focus/phase labels are authored constants
// (no quotes or backslashes), so no escaping is required. Header-only +
// Vulkan-free so the persistence seam remains headless.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

#include "gameplay/GameSystem.h"
#include "persistence/BoundedFormat.h"
#include "persistence/BasicTrainingSummaryWriter.h"
#include "persistence/AttackExposureWriter.h"
#include "persistence/SessionArtifactSchemas.h"
#include "persistence/SidecarFile.h"

namespace mdojo {

// `ok` reports finite prefix numbers, prefix/chunk fit and nested receipt
// validity. Any failure returns an empty body; finalization never persists a
// partial receipt. Strings are assembled only downstream, outside the accepted
// gameplay-frame path.
inline std::string combatSummaryJson(const SessionSummary& s, bool* ok = nullptr,
                                     uint64_t recordingSessionId = 0) {
    // JSON has no NaN/infinity number literals. These fields are always emitted,
    // including focus strength when the drill is unavailable. Reject rather
    // than inventing replacement evidence; nested encoders retain their rules.
    if (!std::isfinite(s.durationSeconds) ||
        !std::isfinite(s.hullRemaining) ||
        !std::isfinite(s.stageSeconds) ||
        !std::isfinite(s.basicDrill.focusStrength01)) {
        if (ok) *ok = false;
        return {};
    }
    char buf[1920];
    if (s.basicTraining.available && (!s.attackExposure.available ||
        s.attackExposure.blockCount != s.basicTraining.blockCount ||
        !completeAttackBlockAttribution(s.attackExposure))) {
        if (ok) *ok = false;
        return {};
    }
    // An authored Basic arcade cut must have a corresponding one-shot
    // originating core-intercept follow-up in that same completed block.
    // This guards the final sidecar against a plausible-looking but
    // attribution-incomplete game-model kill total.
    if (s.basicTraining.available) {
        for (std::size_t i = 0; i < s.basicTraining.blockCount; ++i) {
            if (s.attackExposure.blocks[i].cutFollowups.outcomes[
                    static_cast<std::size_t>(AttackCutFollowupOutcome::ArcadeModeledCommitted)] !=
                s.basicTraining.blocks[i].counts.modeledCutKills) {
                if (ok) *ok = false;
                return {};
            }
        }
    }
    const BasicDrillSessionSummary& drill = s.basicDrill;
    const bool fit = formatInto(buf, sizeof(buf),
        "{\n"
        "  \"schema\": \"%s\",\n"
        "  \"recordingSessionId\": %llu,\n"
        "  \"mode\": \"%s\",\n"
        "  \"stage\": \"%s\",\n"
        "  \"frames\": %u,\n"
        "  \"durationSeconds\": %.3f,\n"
        "  \"score\": %u,\n"
        "  \"deflections\": %u,\n"
        "  \"dronesDestroyed\": %u,\n"
        "  \"modeledCutKills\": %u,\n"
        "  \"hitsTaken\": %u,\n"
        "  \"offHandBlocks\": %u,\n"
        "  \"bestCombo\": %u,\n"
        "  \"focusBonusPoints\": %u,\n"
        "  \"hullRemaining\": %.1f,\n"
        "  \"stageSeconds\": %.3f,\n"
        "  \"stagesCleared\": %u,\n"
        "  \"holdsCompleted\": %u,\n"
        "  \"basicDrill\": {\n"
        "    \"available\": %s,\n"
        "    \"focus\": \"%s\",\n"
        "    \"focusStrength01\": %.3f,\n"
        "    \"completedDrills\": %u,\n"
        "    \"targetActions\": %u,\n"
        "    \"defenseActions\": %u,\n"
        "    \"targetCurriculumCredits\": %u,\n"
        "    \"defenseCurriculumCredits\": %u,\n"
        "    \"adaptiveBonusCredits\": %u,\n"
        "    \"spatialSymmetryQualifiedBlocks\": %u,\n"
        "    \"finalPhase\": \"%s\",\n"
        "    \"phaseTargetCredits\": %u,\n"
        "    \"phaseTargetGoal\": %u,\n"
        "    \"phaseDefenseCredits\": %u,\n"
        "    \"phaseDefenseGoal\": %u\n"
        "  },\n"
        "  \"outcome\": \"%s\",\n"
        "  \"basicTraining\": ",
        kCombatSummarySchema,
        static_cast<unsigned long long>(recordingSessionId),
        s.mode, s.stage, s.frames, s.durationSeconds, s.score, s.deflections,
        s.dronesDestroyed, s.modeledCutKills, s.hitsTaken, s.offHandBlocks, s.bestCombo, s.focusBonusPoints,
        static_cast<double>(s.hullRemaining),
        static_cast<double>(s.stageSeconds), s.stagesCleared, s.holdsCompleted,
        drill.available ? "true" : "false",
        basicDrillFocusName(drill.focus),
        static_cast<double>(drill.focusStrength01),
        drill.completedDrills,
        drill.targetActions,
        drill.defenseActions,
        drill.targetCurriculumCredits,
        drill.defenseCurriculumCredits,
        drill.adaptiveBonusCredits,
        drill.spatialSymmetryQualifiedBlocks,
        basicDrillPhaseName(drill.finalPhase),
        drill.phaseTargetCredits,
        drill.phaseTargetGoal,
        drill.phaseDefenseCredits,
        drill.phaseDefenseGoal,
        s.defeated ? "defeated" : "active");
    bool trainingFit = false;
    const auto training = basicTrainingSummaryJson(s.basicTraining, trainingFit);
    bool exposureFit = false;
    const auto exposure = attackExposureJson(s.attackExposure, exposureFit);
    if (ok) *ok = fit && trainingFit && exposureFit;
    if (!fit || !trainingFit || !exposureFit) return {};
    return std::string(buf) + training + ",\n  \"attackExposure\": " + exposure + "\n}\n";
}

inline bool writeCombatSummary(const std::string& path, const SessionSummary& s,
                               uint64_t recordingSessionId = 0) {
    bool fit = true;
    const std::string json = combatSummaryJson(s, &fit, recordingSessionId);
    if (!fit) return false;
    return writeSidecarText(path, json);
}

}  // namespace mdojo
