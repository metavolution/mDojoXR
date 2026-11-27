// Contract: app/SessionOutcomeInputFactory.h — the composition root projects
// one final snapshot into persistence without allowing incomplete recordings
// to publish an identity, path, or raw-frame count.

#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

#include "app/SessionOutcomeInputFactory.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

mdojo::SessionSnapshot sessionSnapshot() {
    mdojo::SessionSnapshot session;
    session.combat.frames = 8;
    session.combat.durationSeconds = 3.5;
    return session;
}

bool checkCompletedRecordingKeepsTerminalFactsTogether() {
    const mdojo::SessionSnapshot session = sessionSnapshot();
    const mdojo::AchievementSet achievements{};
    mdojo::SessionRunContext context;
    std::snprintf(context.selectedMode, sizeof(context.selectedMode), "%s", "wellness");
    const mdojo::FinalizedRecording recording{
        .completedPath = "sessions/complete.mdojoxr",
        .sessionId = 42,
        .framesWritten = 9,
        .status = mdojo::RecordingFinalizationStatus::Completed,
    };
    mdojo::PresentationEvidence evidence;
    evidence.requestedFrame = 8;
    evidence.imagePath = "sessions/frame-000008.ppm";

    const mdojo::SessionOutcomeInput outcome = mdojo::makeSessionOutcomeInput({
        .session = session,
        .achievements = achievements,
        .context = context,
        .recording = recording,
        .sessionDir = "sessions",
        .incompleteRun = false,
        .presentationEvidence = std::move(evidence),
    });
    if (outcome.combat.frames != 8 || outcome.completedSessionSteps != 8 ||
        outcome.durationSeconds != 3.5 || outcome.recordingPath != "sessions/complete.mdojoxr" ||
        outcome.recordingSessionId != 42 || outcome.recordedTrackingFrames != 9 ||
        outcome.incompleteRun ||
        std::strcmp(outcome.context.selectedMode, "wellness") != 0 ||
        !outcome.presentationEvidence.has_value() ||
        outcome.presentationEvidence->requestedFrame != 8) {
        return fail("completed terminal facts were not projected together");
    }
    return true;
}

bool checkIncompleteRecordingCannotPublishStaleFacts() {
    const mdojo::SessionSnapshot session = sessionSnapshot();
    const mdojo::AchievementSet achievements{};
    const mdojo::SessionRunContext context{};
    // Deliberately malformed: production callers get this sanitized by
    // finalizeRecording(), while this proves the terminal factory remains a
    // second fault-tolerant boundary.
    const mdojo::FinalizedRecording stale{
        .completedPath = "sessions/stale.mdojoxr",
        .sessionId = 99,
        .framesWritten = 999,
        .status = mdojo::RecordingFinalizationStatus::Failed,
    };

    const mdojo::SessionOutcomeInput outcome = mdojo::makeSessionOutcomeInput({
        .session = session,
        .achievements = achievements,
        .context = context,
        .recording = stale,
        .sessionDir = "sessions",
        .incompleteRun = true,
        .presentationEvidence = std::nullopt,
    });
    if (!outcome.recordingPath.empty() || outcome.recordingSessionId != 0 ||
        outcome.recordedTrackingFrames != 0 || outcome.completedSessionSteps != 8 ||
        !outcome.incompleteRun || outcome.presentationEvidence.has_value()) {
        return fail("incomplete recording published stale persistence identity");
    }
    return true;
}

}  // namespace

int main() {
    if (!checkCompletedRecordingKeepsTerminalFactsTogether()) return 1;
    if (!checkIncompleteRecordingCannotPublishStaleFacts()) return 1;
    std::puts("session_outcome_input_factory_contract: OK");
    return 0;
}
