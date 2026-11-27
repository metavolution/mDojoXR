#include "tracking/TrackingPipeline.h"

#include <cmath>
#include <cstdio>
#include <exception>
#include <limits>
#include <optional>
#include <numbers>
#include <stdexcept>
#include <utility>

#include "tracking/DesktopTrackingSource.h"
#include "tracking/MockTrackingSource.h"
#include "tracking/ReplayTrackingSource.h"

namespace mdojo {

TrackingPipeline::TrackingPipeline(const TrackingPipelineConfig& config)
    : m_liveBodyCalibration(makeReachReferenceCalibration(
          config.liveReachReferenceM, BodyCalibrationSource::UserMeasured)),
      m_guidedReachCalibration(config.guidedReachCalibration),
      m_replayOnce(config.replayOnce),
      m_mockGuardDrill(config.mockGuardDrill),
      m_mockQuestAutomation(config.mockQuestAutomation),
      m_mockQuestHeadYaw(config.mockQuestHeadYaw),
      m_mockQuestHeadYawStartSeconds(config.mockQuestHeadYawStartSeconds),
      m_mockQuestViewPose(config.mockQuestViewPose),
      m_mockControllerDropout(config.mockControllerDropout),
      m_mockHeadsetDropout(config.mockHeadsetDropout) {
    if (m_mockQuestHeadYaw && (!m_mockQuestAutomation ||
            !std::isfinite(*m_mockQuestHeadYaw) ||
            std::abs(*m_mockQuestHeadYaw) > std::numbers::pi_v<float> ||
            !std::isfinite(m_mockQuestHeadYawStartSeconds) || m_mockQuestHeadYawStartSeconds < 0.0))
        throw std::invalid_argument("fixed mock head yaw requires valid Quest automation");
    if (!m_mockQuestViewPose.valid() ||
        (m_mockQuestViewPose != MockQuestViewPose{} && (!m_mockQuestAutomation || !m_mockQuestHeadYaw)))
        throw std::invalid_argument("fixed mock pose requires valid Quest automation");
    if (!config.replayPath.empty()) {
        // Selection and readiness are different facts. Keep the replay owner
        // on rejection so an unavailable recording cannot select another
        // source or open an originating recorder through this pipeline.
        m_replay = std::make_unique<ReplayTrackingSource>();
        const std::uint64_t maxRecordingBytes = config.replayMaxRecordingBytes.value_or(
            ReplayTrackingSource::kDefaultMaxRecordingBytes);
        const std::uint64_t maxDecodedFrameBytes = config.replayMaxDecodedFrameBytes.value_or(
            ReplayTrackingSource::kDefaultMaxDecodedFrameBytes);
        if (!m_replay->load(config.replayPath, maxRecordingBytes, maxDecodedFrameBytes)) {
            std::fprintf(stderr, "[mdojoxr] replay unavailable: %s\n",
                         m_replay->error().c_str());
        }
    }

    if (!m_replay && config.enableXR) {
        if (config.borrowedXRSource != nullptr) {
            // Borrowed means lifecycle-managed elsewhere. Selecting the source
            // does not imply that every frame is immediately sampleable;
            // TemporarilyUnavailable remains the typed per-frame fallback path.
            m_xrSource = config.borrowedXRSource;
            m_xrLive = true;
        } else if (m_headlessXr.initialize()) {
            m_xrSource = &m_headlessXr;
            m_xrLive = true;
        }
        if (m_xrLive) {
            // Acquisition continuity belongs to either selected XR provider,
            // including the tracking-only session owned by this pipeline.
            m_lastXrContinuityGeneration = m_xrSource->continuityGeneration();
            m_hasXrContinuityGeneration = true;
        }
    }
    if (!m_replay && config.enableXR && !m_xrLive) {
        std::printf("[mdojoxr] no XR session — using %s tracking\n",
                    config.basicGame ? "mouse/keyboard"
                              : (m_mockGuardDrill ? "mock guard drill" : "mock saber-swing"));
    }
    if (!m_replay && config.basicGame) {
        m_desktop = std::make_unique<DesktopTrackingSource>();
    }

    // Freeze selected source policy, including rejected replay. replaying()
    // separately reports readiness for the shared startup gate. m_xrLive may
    // change later as a health fact; startup identity remains stable.
    m_launchFacts = TrackingLaunchFacts{
        .startupSource = resolveTrackingStartupSource({
            .replaying = static_cast<bool>(m_replay),
            .xrLive = m_xrLive,
            .desktopSourceAvailable = static_cast<bool>(m_desktop),
            .mockGuardDrill = m_mockGuardDrill,
        }),
        .liveReachReferenceStartupM = m_liveBodyCalibration.reachReferenceM,
        .guidedReachCalibrationEnabled = config.guidedReachCalibration,
        .mockControllerDropout = m_mockControllerDropout,
        .mockHeadsetDropout = m_mockHeadsetDropout,
    };

    if (!m_replay && reachReferenceAvailable(m_liveBodyCalibration)) {
        std::printf("[mdojoxr] live reach calibration: %.3f m (%s, protocol v%u)\n",
                    static_cast<double>(m_liveBodyCalibration.reachReferenceM),
                    bodyCalibrationSourceName(static_cast<BodyCalibrationSource>(
                        m_liveBodyCalibration.source)),
                    static_cast<unsigned>(m_liveBodyCalibration.protocolRevision));
    }
}

TrackingPipeline::~TrackingPipeline() noexcept {
    try {
        shutdown();
    } catch (...) {
        // Explicit shutdown preserves recorder exceptions for the host. The
        // fallback destructor must also be safe during another exception's unwind.
        std::fprintf(stderr, "[mdojoxr] tracking cleanup encountered a finalization exception\n");
    }
}

TrackingPipeline::RecordingStartResult TrackingPipeline::beginRecording(
    const std::string& sessionDir) {
    if (m_shutdown) return {RecordingStartStatus::PipelineRetired};
    if (m_replay) return {RecordingStartStatus::ReplayReadOnly};
    // Do not let a duplicate start poison an active writer, or let a retry
    // after a failed start create a later partial stream inside this run.
    if (m_recorder.recordingAttempted()) {
        return {RecordingStartStatus::AlreadyAttempted};
    }
    // This run's canonical origin is already committed. Starting now would
    // record only a suffix; reject before the writer creates any artifact.
    // Failed capture attempts leave m_hasCaptured false and admission open.
    if (m_hasCaptured) return {RecordingStartStatus::CaptureAlreadyStarted};
    return {m_recorder.begin(sessionDir)
                ? RecordingStartStatus::Started
                : RecordingStartStatus::WriterUnavailable};
}

TrackingPipeline::CaptureResult TrackingPipeline::capture(double appTimeSeconds) {
    // Retirement precedes source selection: neither replay nor a fallback may
    // produce another accepted frame after this run's final recording receipt.
    if (m_shutdown) {
        return TrackingFailure{CaptureFailureReason::PipelineRetired};
    }

    if (m_replay) {
        if (!m_replay->valid()) {
            return TrackingFailure{
                .reason = CaptureFailureReason::ReplayUnavailable,
                .replayFailure = m_replay->playbackFailure(),
            };
        }

        const std::optional<ReplayTrackingSource::ReplaySample> replay =
            m_replay->nextSample(!m_replayOnce);
        if (!replay) {
            const ReplayPlaybackFailure failure = m_replay->playbackFailure();
            if (failure != ReplayPlaybackFailure::None) {
                return TrackingFailure{
                    .reason = CaptureFailureReason::ReplayPlaybackFailed,
                    .replayFailure = failure,
                };
            }
            return TrackingEnd{CaptureEndReason::ReplayExhausted};
        }
        return TrackingSample{
            .frame = replay->frame,
            .simulationTimeSeconds = replay->simulationTimeSeconds,
            .live = false,
            .acquisitionContinuityReset =
                replay->frame.acquisitionContinuity == AcquisitionContinuity::Reset,
            .replayLoopRestart = replay->beginsNewLoop,
            .endAfterSample = m_replayOnce && m_replay->exhausted()
                ? std::optional{CaptureEndReason::ReplayExhausted}
                : std::nullopt,
        };
    }

    // Source time is part of recorder truth. Refuse an invalid or backward
    // live/desktop/mock admission before a source is sampled, a canonical
    // frame is indexed, or the recorder observes anything. Replay carries
    // prevalidated persisted timestamps and deliberately bypasses this path.
    if (!std::isfinite(appTimeSeconds) ||
        (m_hasCaptured && appTimeSeconds < m_lastCaptureTime)) {
        return TrackingFailure{CaptureFailureReason::InvalidCaptureTime};
    }

    XRSample sample;
    bool live = false;
    bool acquisitionContinuityReset = false;
    std::uint64_t sampledXrContinuityGeneration = m_lastXrContinuityGeneration;
    if (m_xrLive) {
        const OpenXRSampleResult xrResult = m_xrSource != nullptr
            ? m_xrSource->sample(sample)
            : OpenXRSampleResult{OpenXRSampleStatus::SessionEnded,
                                 OpenXRFailureStage::None, 0};
        switch (xrResult.status) {
            case OpenXRSampleStatus::Sampled:
                live = true;
                sampledXrContinuityGeneration = m_xrSource != nullptr
                    ? m_xrSource->continuityGeneration()
                    : m_lastXrContinuityGeneration;
                acquisitionContinuityReset =
                    m_hasXrContinuityGeneration &&
                    sampledXrContinuityGeneration != m_lastXrContinuityGeneration;
                break;
            case OpenXRSampleStatus::TemporarilyUnavailable:
                // Preserve the XR session and use the normal per-frame fallback.
                break;
            case OpenXRSampleStatus::SessionEnded:
                std::printf("[mdojoxr] OpenXR tracking session ended — retiring XR source\n");
                m_xrLive = false;
                m_guidedReachCalibration.interrupt();
                break;
            case OpenXRSampleStatus::Failure:
                std::fprintf(stderr,
                             "[mdojoxr] OpenXR tracking failure at %s (%d) — retiring XR source\n",
                             openXRFailureStageName(xrResult.failureStage),
                             xrResult.nativeResult);
                m_xrLive = false;
                m_guidedReachCalibration.interrupt();
                break;
        }
    }
    const TrackingSourceKind sourceKind = resolveLiveCaptureSource(
        live, static_cast<bool>(m_desktop), m_mockGuardDrill);
    // Desktop and mock sources convert this value to signed nanoseconds.
    // A finite double is not necessarily representable as int64 nanoseconds;
    // reject it before the source performs an out-of-range float-to-int cast.
    // Live XR owns its own timestamp, and replay is handled above.
    if (sourceKind != TrackingSourceKind::LiveXR) {
        constexpr double kInt64Limit = 9223372036854775808.0; // 2^63
        const double timestampNs = appTimeSeconds * 1.0e9;
        if (!std::isfinite(timestampNs) || timestampNs < -kInt64Limit ||
            timestampNs >= kInt64Limit) {
            return TrackingFailure{CaptureFailureReason::InvalidCaptureTime};
        }
    }
    // The desktop source integrates movement and swing state while sampling.
    // Keep those mutations private until the resulting frame is admitted.
    std::optional<DesktopTrackingSource> desktopCandidate;
    switch (sourceKind) {
        case TrackingSourceKind::LiveXR:
            // `m_xrSource->sample()` already populated `sample`. Do not overwrite a
            // valid live result with fallback data.
            break;
        case TrackingSourceKind::Desktop: {
            float dt = 0.0f;
            if (m_hasCaptured) {
                const double elapsed = appTimeSeconds - m_lastCaptureTime;
                // A previous live-XR timestamp can be much farther away than
                // the synthetic timestamp range. Do not narrow an overflowing
                // interval or let the desktop reach integrator overflow while
                // multiplying it. Missing time does not invent desktop motion.
                constexpr double kMaxDesktopElapsed =
                    static_cast<double>(std::numeric_limits<float>::max()) /
                    DesktopTrackingSource::kReachRate;
                if (std::isfinite(elapsed) && elapsed >= 0.0 &&
                    elapsed <= kMaxDesktopElapsed) {
                    dt = static_cast<float>(elapsed);
                }
            }
            desktopCandidate.emplace(*m_desktop);
            sample = desktopCandidate->sample(m_desktopInput, appTimeSeconds, dt);
            break;
        }
        case TrackingSourceKind::MockSaber:
        case TrackingSourceKind::MockGuardDrill:
            sample = m_mockQuestAutomation ? mockQuestAutomationSample(appTimeSeconds, m_mockQuestHeadYaw, m_mockQuestHeadYawStartSeconds, m_mockQuestViewPose)
                : sourceKind == TrackingSourceKind::MockGuardDrill
                ? mockGuardDrillSample(appTimeSeconds)
                : mockSaberSwingSample(appTimeSeconds);
            if (m_mockHeadsetDropout) {
                applyMockHeadsetDropout(sample, appTimeSeconds);
            }
            if (m_mockControllerDropout) {
                applyMockControllerDropout(sample, appTimeSeconds);
            }
            break;
    }
    // A candidate must clear the same semantic gate used by recording and
    // replay before any consumer observes it. In particular, a bad live
    // pose must never reach rules, spatial audio, or camera math merely
    // because persistence happens to be disabled for this run.
    // The gesture protocol is value-only. Stage it alongside the frame so a
    // malformed pose/input cannot publish hold samples, outcomes or a reference
    // that was never part of admitted canonical evidence. No heap state or
    // second frame-validation pass is needed.
    std::optional<GuidedReachCalibration> guidedCalibrationCandidate;
    BodyCalibration acquiredCalibration;
    BodyCalibration bodyCalibration;
    switch (sourceKind) {
        case TrackingSourceKind::LiveXR: {
            guidedCalibrationCandidate.emplace(m_guidedReachCalibration);
            if (acquisitionContinuityReset) {
                // The first admitted frame of a replacement origin interrupts
                // the old hold once. Rejected candidates discard this change.
                guidedCalibrationCandidate->interrupt();
            }
            const bool secondaryPressed =
                (sample.rightState.buttons & ControllerButton::Secondary) != 0;
            acquiredCalibration = guidedCalibrationCandidate->observe(
                appTimeSeconds, sample, sample.rightSecondaryAvailable, secondaryPressed);
            bodyCalibration = reachReferenceAvailable(acquiredCalibration)
                ? acquiredCalibration : m_liveBodyCalibration;
            break;
        }
        case TrackingSourceKind::Desktop:
            bodyCalibration = DesktopTrackingSource::bodyCalibration();
            break;
        case TrackingSourceKind::MockSaber:
        case TrackingSourceKind::MockGuardDrill:
            bodyCalibration = mockBodyCalibration();
            break;
    }
    const TrackingFrame frame = m_frameBuilder.previewFrame(
        sample, appTimeSeconds, sourceKind, bodyCalibration, acquisitionContinuityReset);
    const TrackingFrameValidationIssue validationIssue =
        trackingFrameValidationIssue(frame, nullptr);
    if (validationIssue != TrackingFrameValidationIssue::None) {
        return TrackingFailure{
            .reason = CaptureFailureReason::InvalidTrackingSample,
            .validationIssue = validationIssue,
        };
    }

    // Publish sample-derived state only after admission. Guided observations
    // and origin resets describe the same accepted frame as the canonical
    // index, timestamp baseline, recorder observation and live telemetry.
    if (desktopCandidate) {
        *m_desktop = std::move(*desktopCandidate);
    }
    if (guidedCalibrationCandidate) {
        m_guidedReachCalibration = *guidedCalibrationCandidate;
        m_liveBodyCalibration = bodyCalibration;
    } else if (m_xrLive) {
        // XR is temporarily unavailable and this fallback was admitted. Missing
        // live input cannot complete a held calibration gesture on return.
        // interrupt() ends an active hold once; later fallback adds no outcome.
        // Preserve the stored live reference: this frame's authored reference
        // belongs only to its desktop/mock source.
        m_guidedReachCalibration.interrupt();
    }
    m_frameBuilder.acceptFrame();
    m_lastCaptureTime = appTimeSeconds;
    m_hasCaptured = true;
    if (live) {
        ++m_liveTrackedFrames;
        // Commit the baseline with every admitted live frame. Rejected source
        // candidates and admitted fallbacks must not consume an XR boundary.
        m_lastXrContinuityGeneration = sampledXrContinuityGeneration;
        m_hasXrContinuityGeneration = true;
    }
    if (reachReferenceAvailable(acquiredCalibration)) {
        std::printf("[mdojoxr] guided reach calibration committed: %.3f m "
                    "(protocol v%u)\n",
                    static_cast<double>(acquiredCalibration.reachReferenceM),
                    static_cast<unsigned>(acquiredCalibration.protocolRevision));
    }
    m_recorder.observe(frame);
    return TrackingSample{
        .frame = frame,
        .simulationTimeSeconds = appTimeSeconds,
        .live = live,
        .acquisitionContinuityReset = frame.acquisitionContinuity == AcquisitionContinuity::Reset,
        .replayLoopRestart = false,
        .endAfterSample = std::nullopt,
    };
}

bool TrackingPipeline::replaying() const {
    return m_replay && m_replay->valid();
}

const char* TrackingPipeline::replayLoadError() const noexcept {
    if (!m_replay || m_replay->valid() || m_replay->error().empty()) return nullptr;
    return m_replay->error().c_str();
}

size_t TrackingPipeline::replayFrameCount() const {
    return m_replay ? m_replay->frameCount() : 0;
}

ReplayRecordingIdentity TrackingPipeline::replayIdentity() const {
    return m_replay ? m_replay->identity() : ReplayRecordingIdentity{};
}

const RecordingFinalization& TrackingPipeline::shutdown() {
    if (m_shutdown) return m_recordingFinalization;

    const bool recordingAttempted = m_recorder.recordingAttempted();
    bool recordingOk = false;
    std::exception_ptr recordingException;
    try {
        recordingOk = m_recorder.end();
    } catch (...) {
        // The recorder has retained its first failure phase. Finish terminal
        // retirement before returning the same exception to an explicit caller.
        recordingException = std::current_exception();
    }
    m_recordingFinalization = {};
    m_recordingFinalization.failureStage = m_recorder.failureStage();
    if (!recordingAttempted) {
        m_recordingFinalization.status = RecordingFinalizationStatus::NotAttempted;
        m_recordingFinalization.failureStage = RecordingFailureStage::None;
    } else if (!recordingOk) {
        m_recordingFinalization.status = RecordingFinalizationStatus::Failed;
        if (m_recordingFinalization.failureStage == RecordingFailureStage::None) {
            m_recordingFinalization.failureStage = RecordingFailureStage::Unknown;
        }
    } else {
        m_recordingFinalization.completedPath = m_recorder.completedFilePath();
        m_recordingFinalization.completedSessionId = m_recorder.completedSessionId();
        m_recordingFinalization.framesWritten = m_recorder.framesWritten();
        // A writer success without the identity needed to bind outcome
        // sidecars is not a usable completed recording. Report the boundary
        // inconsistency as failure instead of letting the host infer success.
        if (m_recordingFinalization.completedPath.empty() ||
            m_recordingFinalization.completedSessionId == 0) {
            m_recordingFinalization.status = RecordingFinalizationStatus::Failed;
            m_recordingFinalization.failureStage = RecordingFailureStage::InvalidReceipt;
        } else {
            m_recordingFinalization.status = RecordingFinalizationStatus::Completed;
        }
    }
    // Only the default headless source is owned here. A graphics-backed host
    // that lent its XR source remains responsible for its XrSession lifetime.
    m_headlessXr.shutdown();
    // Release only our sampling handle. A borrowed adapter may outlive this
    // pipeline or already have no native target; its owner controls teardown.
    m_xrSource = nullptr;
    m_xrLive = false;
    m_shutdown = true;
    if (recordingException) std::rethrow_exception(recordingException);
    return m_recordingFinalization;
}

}  // namespace mdojo
