#pragma once

// Resolved, value-only plan for one durable session.
//
// A SessionRunPlan is the semantic hand-off from composition to execution. It
// contains no raw CLI/options object and performs no IO or policy resolution.
// Desktop, Quest, finalization, and future headless hosts can therefore share
// the same run meaning without importing the machinery that produced it.

#include "app/GameMode.h"
#include "app/RecordingPolicy.h"
#include "app/RunObjective.h"
#include "app/RunTermination.h"
#include "gameplay/GameSystemSpec.h"
#include "session/SessionInterpretation.h"
#include "tracking/ReplayRecordingIdentity.h"
#include "training/FocusPlan.h"

namespace mdojo {

struct SessionRunPlan {
    GameMode mode = GameMode::Basic;
    RunObjective objective{};
    FocusPlan focusPlan{};
    GameSystemSpec gameSystem{};
    RunTerminationPolicy termination{};
    RecordingPolicy recordingPolicy = RecordingPolicy::BestEffort;
    SessionInterpretationKind interpretationKind =
        SessionInterpretationKind::OriginatingEvaluation;
    ReplayRecordingIdentity replayIdentity{};
    bool replayRun = false;
};

}  // namespace mdojo
