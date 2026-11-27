#pragma once

// Shared durable-session startup transaction.
//
// Platform roots deliberately keep different native ordering: desktop can
// create TrackingPipeline before Vulkan, while Quest must first create the
// graphics-backed XrSession whose tracking adapter the pipeline borrows. Once
// a TrackingPipeline exists, however, replay admission, recording policy,
// career-derived training intent, semantic run planning, and terminal evidence
// planning must be identical.
// This helper owns exactly that common boundary and no presentation resource.

#include "app/AppOptions.h"
#include "app/GameModeResolver.h"
#include "app/RecordingAdmission.h"
#include "app/SessionEvidencePlanResolver.h"
#include "app/SessionRunPlanResolver.h"
#include "persistence/CareerProfileWriter.h"
#include "tracking/TrackingPipeline.h"

namespace mdojo {

enum class SessionRunPreparationFailure {
    None,
    RequestedReplayUnavailable,
    RequiredRecordingUnavailable,
};

struct SessionRunPreparation {
    SessionRunPreparationFailure failure = SessionRunPreparationFailure::None;
    RecordingAdmission recording{};
    CareerProfile career{};
    SessionEvidencePlan evidence{};
    SessionRunPlan plan{};

    [[nodiscard]] bool ready() const noexcept {
        return failure == SessionRunPreparationFailure::None;
    }
};

[[nodiscard]] inline SessionRunPreparation prepareSessionRun(
    const AppOptions& options,
    TrackingPipeline& tracking) {
    SessionRunPreparation prepared;
    prepared.evidence = resolveSessionEvidencePlan(options);

    // A requested replay is a source-admission requirement. Reject it before a
    // recording attempt or career/session construction so an invalid evidence
    // input cannot partially start another run mode.
    if (!options.replayPath.empty() && !tracking.replaying()) {
        prepared.failure = SessionRunPreparationFailure::RequestedReplayUnavailable;
        return prepared;
    }

    prepared.recording = admitSessionRecording(
        tracking, options.recordingPolicy, prepared.evidence.sessionDir);
    if (prepared.recording.blocksRun) {
        prepared.failure = SessionRunPreparationFailure::RequiredRecordingUnavailable;
        return prepared;
    }

    prepared.career = loadCareerProfile(prepared.evidence.sessionDir + "/career.json");
    const GameMode mode = resolveGameMode(options);
    prepared.plan = resolveSessionRunPlan(
        options, mode, prepared.career, tracking.replaying(),
        tracking.replayIdentity());
    return prepared;
}

}  // namespace mdojo
