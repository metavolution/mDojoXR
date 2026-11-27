#pragma once

#include <cstdint>
#include <string>

#include "tracking/RecordingFinalization.h"

namespace mdojo {

// The pipeline receipt borrows its path from the recorder. Copy the only
// publishable recording facts at the application handoff so shutdown code can
// safely pass one durable value to presentation evidence and persistence.
// Incomplete receipts intentionally publish no identity or frame count.
struct FinalizedRecording {
    std::string completedPath;
    uint64_t sessionId = 0;
    uint64_t framesWritten = 0;
    RecordingFinalizationStatus status = RecordingFinalizationStatus::NotAttempted;
    RecordingFailureStage failureStage = RecordingFailureStage::None;

    [[nodiscard]] bool completed() const noexcept {
        return status == RecordingFinalizationStatus::Completed;
    }

    [[nodiscard]] bool failed() const noexcept {
        return status == RecordingFinalizationStatus::Failed;
    }
};

[[nodiscard]] inline FinalizedRecording finalizeRecording(
    const RecordingFinalization& receipt) {
    if (!receipt.completed()) {
        return {
            .completedPath = {},
            .sessionId = 0,
            .framesWritten = 0,
            .status = receipt.status,
            .failureStage = receipt.failureStage,
        };
    }

    return {
        .completedPath = std::string(receipt.completedPath),
        .sessionId = receipt.completedSessionId,
        .framesWritten = receipt.framesWritten,
        .status = RecordingFinalizationStatus::Completed,
        .failureStage = RecordingFailureStage::None,
    };
}

}  // namespace mdojo
