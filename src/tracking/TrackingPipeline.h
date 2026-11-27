#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>

#include "tracking/CanonicalTrackingFrameBuilder.h"
#include "tracking/DesktopInputState.h"
#include "tracking/GuidedReachCalibration.h"
#include "tracking/TrackingLaunchFacts.h"
#include "tracking/ReplayRecordingIdentity.h"
#include "tracking/ReplayPlaybackFailure.h"
#include "tracking/RecordingFinalization.h"
#include "tracking/TrackingFrame.h"
#include "tracking/TrackingFrameValidation.h"
#include "tracking/TrackingRecorder.h"
#include "tracking/MockQuestViewPose.h"
#include "xr/OpenXRSession.h"
#include "xr/XRTrackingSource.h"

namespace mdojo {

class DesktopTrackingSource;
class ReplayTrackingSource;

// Source-selection policy crosses the application/tracking boundary once at
// startup. Group it instead of passing positional booleans so adding a mock
// profile or replay option cannot silently swap source ownership.
struct TrackingPipelineConfig {
    bool        enableXR = false;
    bool        basicGame = false;
    // Explicit live-source calibration. Zero means unavailable. Synthetic
    // sources publish their authored body scale independently.
    float       liveReachReferenceM = 0.0f;
    bool        guidedReachCalibration = false;
    std::string replayPath;
    bool        replayOnce = false;
    bool        mockGuardDrill = false;
    bool        mockQuestAutomation = false;
    std::optional<float> mockQuestHeadYaw;
    double mockQuestHeadYawStartSeconds = 0.0;
    MockQuestViewPose mockQuestViewPose{};
    bool        mockControllerDropout = false;
    bool        mockHeadsetDropout = false;
    // Optional non-owning XR source supplied by a host that already owns an
    // OpenXR session. Quest supplies a stable RebindableXRTrackingSource here:
    // TrackingPipeline samples it but never initializes/shuts down its native
    // XrSession, so whole-island replacement does not require a second session
    // or a dangling borrowed pointer.
    XRTrackingSource* borrowedXRSource = nullptr;
    // Startup-only replay input budget. Omission uses ReplayTrackingSource's
    // default; an explicit zero remains a zero-byte budget. Ignored when no
    // replay is selected. Bounds source bytes, not peak decoded/process memory.
    std::optional<std::uint64_t> replayMaxRecordingBytes = std::nullopt;
    // Independent single-vector decoded-frame storage budget. A zero
    // value admits no nonempty decoded recording. No effect on live sources.
    std::optional<std::uint64_t> replayMaxDecodedFrameBytes = std::nullopt;
};

class TrackingPipeline {
public:
    // Recording lifecycle is a separate fact from capture. The host needs to
    // distinguish an expected replay read-only policy from a writer failure;
    // neither result can change which tracking source supplies frames.
    enum class RecordingStartStatus {
        Started,
        ReplayReadOnly,
        PipelineRetired,
        AlreadyAttempted,
        WriterUnavailable,
        CaptureAlreadyStarted,
    };

    struct RecordingStartResult {
        RecordingStartStatus status = RecordingStartStatus::WriterUnavailable;

        [[nodiscard]] bool started() const noexcept {
            return status == RecordingStartStatus::Started;
        }
    };

    static const char* recordingStartStatusName(RecordingStartStatus status) {
        switch (status) {
            case RecordingStartStatus::Started: return "started";
            case RecordingStartStatus::ReplayReadOnly: return "replay-read-only";
            case RecordingStartStatus::PipelineRetired: return "pipeline-retired";
            case RecordingStartStatus::AlreadyAttempted: return "already-attempted";
            case RecordingStartStatus::WriterUnavailable: return "writer-unavailable";
            case RecordingStartStatus::CaptureAlreadyStarted: return "capture-already-started";
        }
        return "unknown";
    }

    enum class CaptureEndReason {
        ReplayExhausted,
    };

    enum class CaptureFailureReason {
        ReplayUnavailable,
        InvalidCaptureTime,
        InvalidTrackingSample,
        PipelineRetired,
        ReplayPlaybackFailed,
    };

    static const char* captureEndReasonName(CaptureEndReason reason) {
        switch (reason) {
            case CaptureEndReason::ReplayExhausted: return "replay-exhausted";
        }
        return "unknown";
    }

    static const char* captureFailureReasonName(CaptureFailureReason reason) {
        switch (reason) {
            case CaptureFailureReason::ReplayUnavailable: return "replay-unavailable";
            case CaptureFailureReason::InvalidCaptureTime: return "invalid-capture-time";
            case CaptureFailureReason::InvalidTrackingSample: return "invalid-tracking-sample";
            case CaptureFailureReason::PipelineRetired: return "pipeline-retired";
            case CaptureFailureReason::ReplayPlaybackFailed: return "replay-playback-failed";
        }
        return "unknown";
    }

    // Capture has three mutually exclusive source outcomes. Only
    // TrackingSample carries a frame, so End/Failure cannot accidentally enter
    // gameplay as a default or cached TrackingFrame. Recorder health stays
    // separate: an optional recorder can fail while its source provides valid
    // motion and a required recorder remains a termination-policy concern.
    struct TrackingSample {
        TrackingFrame frame{};
        double simulationTimeSeconds = 0.0;
        bool live = false;
        // Derived from the canonical frame's v3 reset edge for live capture
        // and verified replay alike. Recenter/session replacement re-anchors
        // history without claiming a TrackingSourceKind transition. Historical
        // Unknown evidence cannot reconstruct an acquisition reset.
        bool acquisitionContinuityReset = false;
        // A repeated recording begins a new pose-history segment without a
        // different tracking origin. Keep this separate from live-XR rebinding
        // so the session can retain the player's chosen navigation mapping.
        bool replayLoopRestart = false;
        // Present only on the final real sample of a finite source. Hosts may
        // retain established terminal-priority rules while still processing
        // this sample once. A subsequent capture returns TrackingEnd with no
        // frame payload.
        std::optional<CaptureEndReason> endAfterSample;
    };

    struct TrackingEnd {
        CaptureEndReason reason = CaptureEndReason::ReplayExhausted;
    };

    struct TrackingFailure {
        CaptureFailureReason reason = CaptureFailureReason::ReplayUnavailable;
        // Present only when the canonical candidate was rejected by the
        // tracking validation boundary. It is diagnostic provenance, never a
        // replacement frame or an input to recorder/gameplay behavior.
        TrackingFrameValidationIssue validationIssue = TrackingFrameValidationIssue::None;
        // Playback-clock detail is independent of canonical-frame validation.
        ReplayPlaybackFailure replayFailure = ReplayPlaybackFailure::None;
    };

    [[nodiscard]] static const char* captureFailureDetailName(
        const TrackingFailure& failure) noexcept {
        if (failure.reason == CaptureFailureReason::ReplayPlaybackFailed ||
            failure.reason == CaptureFailureReason::ReplayUnavailable) {
            if (failure.replayFailure != ReplayPlaybackFailure::None) {
                return replayPlaybackFailureName(failure.replayFailure);
            }
            return failure.reason == CaptureFailureReason::ReplayPlaybackFailed
                ? "unspecified replay playback failure" : nullptr;
        }
        if (failure.reason != CaptureFailureReason::InvalidTrackingSample) return nullptr;
        if (failure.validationIssue == TrackingFrameValidationIssue::None) {
            return "unspecified validation issue";
        }
        return trackingFrameValidationIssueName(failure.validationIssue);
    }

    using CaptureResult = std::variant<TrackingSample, TrackingEnd, TrackingFailure>;

    // A requested replay is source-exclusive even when loading fails: capture
    // then reports ReplayUnavailable and recording remains read-only. Without
    // replay, live XR wins, then desktop input, then the selected deterministic
    // mock profile. Recorder health never participates in source selection.
    explicit TrackingPipeline(const TrackingPipelineConfig& config = {});
    ~TrackingPipeline() noexcept;

    TrackingPipeline(const TrackingPipeline&) = delete;
    TrackingPipeline& operator=(const TrackingPipeline&) = delete;

    // A pipeline models exactly one run. Its one recording attempt must occur
    // before the first accepted canonical frame; an initial late start returns
    // CaptureAlreadyStarted without touching the writer. Rejected captures do
    // not close admission. A prior attempt still returns AlreadyAttempted;
    // callers must create a new pipeline for a new capture run.
    RecordingStartResult beginRecording(const std::string& sessionDir);
    // shutdown() is terminal for every source, including replay. A later
    // capture reports PipelineRetired without sampling or advancing evidence.
    CaptureResult capture(double appTimeSeconds);
    // Recorder exceptions escape only after terminal retirement and failure
    // receipt retention; repeated shutdown returns that receipt without retrying.
    // Destructor fallback contains those exceptions rather than terminating.
    const RecordingFinalization& shutdown();

    // Basic-game mode: the app pushes the current window input before each
    // capture. Ignored when the pipeline was not built with basicGame.
    void setDesktopInput(const DesktopInputState& input) { m_desktopInput = input; }

    bool xrLive() const { return m_xrLive; }
    // True only for a successfully admitted replay. A rejected replay keeps
    // startupSource() == Replay but cannot yield samples or select a fallback.
    bool replaying() const;
    // Cold-load rejection detail, independent of typed playback-clock faults.
    // nullptr when replay was not selected or was admitted. The text is borrowed
    // from the replay owner and remains valid for this pipeline's lifetime;
    // a report that outlives the pipeline must copy it before returning.
    [[nodiscard]] const char* replayLoadError() const noexcept;
    [[nodiscard]] const TrackingLaunchFacts& launchFacts() const noexcept {
        return m_launchFacts;
    }
    [[nodiscard]] TrackingStartupSource startupSource() const noexcept {
        return m_launchFacts.startupSource;
    }
    size_t replayFrameCount() const;
    ReplayRecordingIdentity replayIdentity() const;
    GuidedReachCalibrationSummary guidedReachCalibrationSummary() const {
        return m_guidedReachCalibration.summary();
    }
    GuidedReachCalibrationState guidedReachCalibrationState() const noexcept {
        return m_guidedReachCalibration.state();
    }
    uint64_t liveTrackedFrames() const { return m_liveTrackedFrames; }
    bool recording() const { return m_recorder.recording(); }
    bool recordingFailed() const { return m_recorder.recordingFailed(); }

private:
    OpenXRSession m_headlessXr;
    XRTrackingSource* m_xrSource = nullptr;
    TrackingRecorder m_recorder;
    CanonicalTrackingFrameBuilder m_frameBuilder;
    std::unique_ptr<DesktopTrackingSource> m_desktop;  // non-null in basic-game
    // Non-null whenever replay was selected, including a rejected load.
    // Readiness belongs to this owner's validated state, not a second flag.
    std::unique_ptr<ReplayTrackingSource> m_replay;
    DesktopInputState m_desktopInput;
    BodyCalibration m_liveBodyCalibration{};
    GuidedReachCalibration m_guidedReachCalibration;
    TrackingLaunchFacts m_launchFacts{};
    // The prior admitted source time guards the only path which constructs a
    // new canonical frame. Invalid attempts must not advance it.
    double m_lastCaptureTime = 0.0;
    bool m_hasCaptured = false;
    bool m_xrLive = false;
    bool m_hasXrContinuityGeneration = false;
    // This acquisition baseline advances only with admitted canonical samples.
    // A new origin's calibration reset is staged until the same validation gate.
    std::uint64_t m_lastXrContinuityGeneration = 0;
    bool m_replayOnce = false;
    bool m_mockGuardDrill = false;
    bool m_mockQuestAutomation = false;
    std::optional<float> m_mockQuestHeadYaw;
    double m_mockQuestHeadYawStartSeconds = 0.0;
    MockQuestViewPose m_mockQuestViewPose{};
    bool m_mockControllerDropout = false;
    bool m_mockHeadsetDropout = false;
    bool m_shutdown = false;
    uint64_t m_liveTrackedFrames = 0;
    RecordingFinalization m_recordingFinalization;
};

}  // namespace mdojo
