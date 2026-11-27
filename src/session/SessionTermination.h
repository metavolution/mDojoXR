#pragma once

// Process/session provenance. This vocabulary belongs to the session boundary:
// persistence serializes it, but does not decide why a session stopped.

namespace mdojo {

enum class SessionTerminationReason {
    WindowClosed,
    FrameLimit,
    SourceTimeLimit,
    RecordingFailed,
    HostFailure,
    ReplayComplete,
    GameplayComplete,
    WallTimeLimit,
};

inline const char* sessionTerminationReasonName(SessionTerminationReason reason) {
    switch (reason) {
        case SessionTerminationReason::WindowClosed: return "window-closed";
        case SessionTerminationReason::FrameLimit: return "frame-limit";
        case SessionTerminationReason::SourceTimeLimit: return "source-time-limit";
        case SessionTerminationReason::RecordingFailed: return "recording-failed";
        case SessionTerminationReason::HostFailure: return "host-failure";
        case SessionTerminationReason::ReplayComplete: return "replay-complete";
        case SessionTerminationReason::GameplayComplete: return "gameplay-complete";
        case SessionTerminationReason::WallTimeLimit: return "wall-time-limit";
    }
    return "unknown";
}

}  // namespace mdojo
