#include <cstdio>
#include <string>

#include "app/FinalizedRecording.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

bool checkCompletedReceiptIsSafelyPublished() {
    std::string pipelineOwnedPath = "sessions/run.mdojoxr";
    const mdojo::RecordingFinalization receipt{
        .status = mdojo::RecordingFinalizationStatus::Completed,
        .completedPath = pipelineOwnedPath,
        .completedSessionId = 42,
        .framesWritten = 128,
    };
    const mdojo::FinalizedRecording recording = mdojo::finalizeRecording(receipt);
    // The receipt borrows this view. Mutating its backing storage after the
    // handoff proves the app's value, rather than the pipeline, owns the path
    // used by later shutdown steps.
    pipelineOwnedPath.assign("retired.mdojoxr");
    if (!recording.completed() || recording.failed() ||
        recording.completedPath != "sessions/run.mdojoxr" ||
        recording.sessionId != 42 || recording.framesWritten != 128 ||
        recording.failureStage != mdojo::RecordingFailureStage::None) {
        return fail("completed receipt was not published intact");
    }
    return true;
}

bool checkIncompleteReceiptCannotPublishStaleIdentity() {
    const mdojo::RecordingFinalization failedReceipt{
        .status = mdojo::RecordingFinalizationStatus::Failed,
        .failureStage = mdojo::RecordingFailureStage::Append,
        .completedPath = "stale.mdojoxr",
        .completedSessionId = 99,
        .framesWritten = 999,
    };
    const mdojo::FinalizedRecording failed = mdojo::finalizeRecording(failedReceipt);
    if (failed.completed() || !failed.failed() || !failed.completedPath.empty() ||
        failed.sessionId != 0 || failed.framesWritten != 0 ||
        failed.failureStage != mdojo::RecordingFailureStage::Append) {
        return fail("failed receipt published stale recording identity");
    }

    const mdojo::FinalizedRecording notAttempted = mdojo::finalizeRecording({});
    if (notAttempted.completed() || notAttempted.failed() || !notAttempted.completedPath.empty() ||
        notAttempted.sessionId != 0 || notAttempted.framesWritten != 0 ||
        notAttempted.failureStage != mdojo::RecordingFailureStage::None) {
        return fail("not-attempted receipt published recording facts");
    }
    return true;
}

}  // namespace

int main() {
    if (!checkCompletedReceiptIsSafelyPublished()) return 1;
    if (!checkIncompleteReceiptCannotPublishStaleIdentity()) return 1;
    std::printf("finalized recording contract ok\n");
    return 0;
}
