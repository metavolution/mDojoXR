#pragma once

// The final app-to-persistence handoff. It gathers terminal session truth
// exactly once after the frame loop: gameplay/analytics snapshots remain
// values from SessionRuntime, while recording identity remains authoritative
// only when FinalizedRecording says it completed. This keeps the composition
// root from reassembling the same cross-domain facts for every sidecar.

#include <optional>
#include <string>
#include <utility>

#include "app/FinalizedRecording.h"
#include "persistence/SessionOutcome.h"
#include "session/SessionSnapshot.h"

namespace mdojo {

struct SessionOutcomeInputFactoryInput {
    const SessionSnapshot& session;
    const AchievementSet& achievements;
    const SessionRunContext& context;
    const FinalizedRecording& recording;
    const std::string& sessionDir;
    bool incompleteRun = false;
    // Screenshot provenance is optional and terminal-only. Take it by value
    // so the factory transfers it once to the persistence writer instead of
    // leaving a second shutdown owner behind.
    std::optional<PresentationEvidence> presentationEvidence;
};

[[nodiscard]] inline SessionOutcomeInput makeSessionOutcomeInput(
    SessionOutcomeInputFactoryInput in) {
    // FinalizedRecording is the primary trust boundary. Rechecking completion
    // here makes this terminal projection fail closed even if a future caller
    // constructs a malformed value with stale path/identity fields.
    const bool recordingCompleted = in.recording.completed();
    return {
        .combat = in.session.combat,
        .movement = in.session.movement,
        .achievements = in.achievements,
        .context = in.context,
        .recordingPath = recordingCompleted ? in.recording.completedPath : std::string{},
        .recordingSessionId = recordingCompleted ? in.recording.sessionId : 0,
        .sessionDir = in.sessionDir,
        .completedSessionSteps = in.session.combat.frames,
        .recordedTrackingFrames = recordingCompleted ? in.recording.framesWritten : 0,
        .durationSeconds = in.session.combat.durationSeconds,
        .incompleteRun = in.incompleteRun,
        .presentationEvidence = std::move(in.presentationEvidence),
    };
}

}  // namespace mdojo
