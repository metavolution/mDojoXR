#pragma once

// XRTrackingSource — the narrow sampling contract between mDojo's canonical
// tracking pipeline and whichever OpenXR session already owns interaction
// state.
//
// Desktop uses the tracking-only OpenXRSession implementation. Quest provides
// the same contract from its *existing* presentation XrSession through a stable
// rebindable adapter instead of creating a second runtime/session. Lifecycle
// intentionally stays out of this interface: the owner that
// creates an XR session also starts/stops it; TrackingPipeline only samples it.

#include <cstdint>

#include "tracking/TrackingFrame.h"

namespace mdojo {

// One raw XR read before canonicalization. Availability of a control is
// source-local capability truth, deliberately separate from the persisted
// ControllerState value. An unavailable action must never masquerade as a
// released button.
struct XRSample {
    // Timestamp in the source's own time domain. A graphics-backed OpenXR
    // adapter should use the predicted display time used to locate its poses;
    // the current headless source uses the XrTime corresponding to host-now.
    int64_t sourceTimestampNs = 0;

    TrackingPose head;
    bool headTracked = false;

    TrackingPose leftPose;
    bool leftTracked = false;
    ControllerState leftState;

    TrackingPose rightPose;
    bool rightTracked = false;
    ControllerState rightState;

    bool leftSecondaryAvailable = false;
    bool rightSecondaryAvailable = false;
};

enum class OpenXRSampleStatus : uint8_t {
    Sampled,
    TemporarilyUnavailable,
    SessionEnded,
    Failure,
};

enum class OpenXRFailureStage : uint8_t {
    None,
    PollEvents,
    BeginSession,
    EndSession,
    WaitFrame,
    BeginFrame,
    ConvertTime,
    SyncActions,
    LocateHead,
    LocateLeftHand,
    LocateRightHand,
    ReadTrigger,
    ReadGrip,
    ReadThumbstick,
    ReadPrimary,
    ReadSecondary,
    ReadMenu,
};

[[nodiscard]] constexpr const char* openXRFailureStageName(OpenXRFailureStage stage) noexcept {
    switch (stage) {
        case OpenXRFailureStage::None: return "none";
        case OpenXRFailureStage::PollEvents: return "poll-events";
        case OpenXRFailureStage::BeginSession: return "begin-session";
        case OpenXRFailureStage::EndSession: return "end-session";
        case OpenXRFailureStage::WaitFrame: return "wait-frame";
        case OpenXRFailureStage::BeginFrame: return "begin-frame";
        case OpenXRFailureStage::ConvertTime: return "convert-time";
        case OpenXRFailureStage::SyncActions: return "sync-actions";
        case OpenXRFailureStage::LocateHead: return "locate-head";
        case OpenXRFailureStage::LocateLeftHand: return "locate-left-hand";
        case OpenXRFailureStage::LocateRightHand: return "locate-right-hand";
        case OpenXRFailureStage::ReadTrigger: return "read-trigger";
        case OpenXRFailureStage::ReadGrip: return "read-grip";
        case OpenXRFailureStage::ReadThumbstick: return "read-thumbstick";
        case OpenXRFailureStage::ReadPrimary: return "read-primary";
        case OpenXRFailureStage::ReadSecondary: return "read-secondary";
        case OpenXRFailureStage::ReadMenu: return "read-menu";
    }
    return "unknown";
}

struct OpenXRSampleResult {
    OpenXRSampleStatus status = OpenXRSampleStatus::TemporarilyUnavailable;
    OpenXRFailureStage failureStage = OpenXRFailureStage::None;
    int32_t nativeResult = 0;

    [[nodiscard]] constexpr bool sampled() const noexcept {
        return status == OpenXRSampleStatus::Sampled;
    }
};

class XRTrackingSource {
public:
    virtual ~XRTrackingSource() = default;
    virtual OpenXRSampleResult sample(XRSample& out) = 0;

    // Acquisition identity associated with the latest successful sample. A
    // source may change its coordinate origin without replacing its session;
    // publish that change when sampling at/after its effective source time.
    // Sources without such notifications keep generation 0. A rebindable host
    // combines these changes with native-session replacement. TrackingPipeline
    // reads identity on Sampled outcomes and commits its baseline only after
    // canonical admission; derived history re-anchors while persisted
    // TrackingSourceKind remains LiveXR. The transient generation itself is
    // not persisted: canonical v3 frames retain the admitted reset edge instead.
    [[nodiscard]] virtual std::uint64_t continuityGeneration() const noexcept {
        return 0;
    }
};

}  // namespace mdojo
