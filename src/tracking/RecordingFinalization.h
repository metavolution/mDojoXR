#pragma once

#include <cstdint>
#include <string_view>

namespace mdojo {

// This is the recorder-to-host boundary, independent of source selection and
// capture. The path remains borrowed until the host snapshots it into its own
// shutdown value; only a completed receipt can identify sidecar-eligible data.
enum class RecordingFinalizationStatus {
    NotAttempted,
    Completed,
    Failed,
};

// Coarse lifecycle provenance for a failed recording. This stays at the
// recorder-to-host boundary: it explains why an artifact is unavailable but
// never becomes tracking, gameplay, or binary-session truth.
enum class RecordingFailureStage {
    None,
    Start,
    Append,
    Finalize,
    InvalidReceipt,
    Unknown,
};

inline const char* recordingFailureStageName(RecordingFailureStage stage) {
    switch (stage) {
        case RecordingFailureStage::None: return "none";
        case RecordingFailureStage::Start: return "start";
        case RecordingFailureStage::Append: return "append";
        case RecordingFailureStage::Finalize: return "finalize";
        case RecordingFailureStage::InvalidReceipt: return "invalid-receipt";
        case RecordingFailureStage::Unknown: return "unknown";
    }
    return "unknown";
}

struct RecordingFinalization {
    RecordingFinalizationStatus status = RecordingFinalizationStatus::NotAttempted;
    RecordingFailureStage failureStage = RecordingFailureStage::None;
    std::string_view completedPath;
    uint64_t completedSessionId = 0;
    uint64_t framesWritten = 0;

    [[nodiscard]] bool completed() const noexcept {
        return status == RecordingFinalizationStatus::Completed;
    }

    [[nodiscard]] bool failed() const noexcept {
        return status == RecordingFinalizationStatus::Failed;
    }
};

inline const char* recordingFinalizationStatusName(RecordingFinalizationStatus status) {
    switch (status) {
        case RecordingFinalizationStatus::NotAttempted: return "not-attempted";
        case RecordingFinalizationStatus::Completed: return "completed";
        case RecordingFinalizationStatus::Failed: return "failed";
    }
    return "unknown";
}

}  // namespace mdojo
