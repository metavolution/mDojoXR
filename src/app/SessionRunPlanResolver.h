#pragma once

// Composition-root resolution of one durable SessionRunPlan.
//
// This is intentionally the only layer in the session-plan path that knows raw
// AppOptions and persisted CareerProfile policy. After resolution, active hosts
// and finalization consume the value-only SessionRunPlan and do not repeat CLI
// precedence, replay interpretation, adaptive tuning, or termination policy.

#include "app/AppOptions.h"
#include "app/GameSystemSpecResolver.h"
#include "app/RunObjectiveResolver.h"
#include "app/SessionRunPlan.h"
#include "persistence/CareerProfile.h"
#include "training/TrainingFocus.h"

namespace mdojo {

[[nodiscard]] inline SessionTuning resolveSessionTuning(
    const FocusPlan& focusPlan,
    bool replayRun) noexcept {
    // Reinterpretation is observational: it must not let current career state
    // bias the gameplay rules used to inspect historical canonical evidence.
    if (replayRun) return {};

    SessionTuning tuning;
    tuning.reachEmphasis = focusPlan.emphasis.reach;
    tuning.symmetryEmphasis = focusPlan.emphasis.symmetry;
    tuning.smoothnessEmphasis = focusPlan.emphasis.smoothness;
    return tuning;
}

[[nodiscard]] inline SessionRunPlan resolveSessionRunPlan(
    const AppOptions& options,
    GameMode mode,
    const CareerProfile& career,
    bool replayRun,
    ReplayRecordingIdentity replayIdentity) {
    SessionRunPlan plan;
    plan.mode = mode;
    plan.objective = resolveRunObjective(mode, options);
    plan.focusPlan = planTrainingFocus(career);
    plan.replayRun = replayRun;
    plan.interpretationKind = replayRun
        ? SessionInterpretationKind::CurrentRuntimeReinterpretation
        : SessionInterpretationKind::OriginatingEvaluation;
    plan.replayIdentity = replayIdentity;
    plan.recordingPolicy = options.recordingPolicy;
    plan.termination = RunTerminationPolicy{
        .maxFrames = options.maxFrames,
        .sessionSeconds = options.sessionSeconds,
        .recordingRequired = recordingRequired(options.recordingPolicy),
    };
    plan.gameSystem = resolveGameSystemSpec(
        mode, options, resolveSessionTuning(plan.focusPlan, replayRun));
    return plan;
}

}  // namespace mdojo
