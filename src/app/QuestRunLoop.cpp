#include "app/QuestRunLoop.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <exception>
#include <optional>
#include <string_view>
#include <variant>

#include "app/ActiveRunTeardown.h"
#include "app/ScreenshotCapture.h"
#include "app/GraphicsQualityControl.h"
#include "app/QuestExerciseSwitch.h"
#include "app/QuestGraphicsInput.h"
#include "app/QuestFrameTraceReport.h"
#include "app/QuestLiveTiming.h"
#include "app/RunStepClock.h"
#include "app/SessionPresentationState.h"
#include "app/QuestHostLifecycle.h"
#include "app/QuestHapticFeedback.h"
#include "app/QuestPresentationRecovery.h"
#include "app/QuestRecoveryRetryPolicy.h"
#include "app/QuestPresentationRuntime.h"
#include "app/RunTermination.h"
#include "app/SessionExecution.h"
#include "app/SessionHostPresentation.h"
#include "app/SessionHostStep.h"
#include "audio/AudioEngine.h"
#include "mgfx/Camera.h"
#include "mgfx/Drawable.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/FrameOutcome.h"
#include "mgfx/vk/XRError.h"
#include "render/DojoGameplayDraw.h"
#include "render/QuestHudDraw.h"
#include "render/QuestThreatAttention.h"
#include "session/SessionReadView.h"
#include "tracking/TrackingFrame.h"
#include "persistence/SidecarFile.h"
#include <nlohmann/json.hpp>

namespace mdojo {

struct QuestRunLoop::LoopState {
    explicit LoopState(ResolvedGraphicsQuality initialGraphics)
        : graphicsQuality(initialGraphics) {}

    // Under an OpenXR compositor, PresentationViewFamily replaces pose and FOV
    // from xrLocateViews; this value contributes only generic camera policy such
    // as near/far clipping. Keeping the default camera here avoids importing the
    // desktop-authored preview layout into the Quest host.
    mgfx::Camera xrViewPolicy{};
    SessionPresentationState sessionPresentation;
    RunStepClock stepClock;
    GraphicsQualityControl graphicsQuality;

    // Quest presentation controls intentionally use the left Touch X/Y
    // buttons. Right B remains available to the guided-reach calibration
    // protocol, and the system/menu action is never repurposed by the app.
    QuestGraphicsInput graphicsInput;

    // A deliberate right-A hold cycles only an explicitly research-enabled
    // Basic run. It never interprets replay samples or rewrites frame input.
    QuestExerciseSwitch exerciseSwitch;
    // Host-owned ephemeral warning attention; no gameplay or recording state.
    QuestThreatAttention threatAttention;
    std::unique_ptr<QuestFrameTrace> frameTrace;
    QuestLiveTiming liveTiming;
    std::optional<float> captureDeckY;
    std::optional<float> captureHeadHeightAboveDeckM;
};

namespace {

constexpr float kQuestAutomatedHeadHeightAboveDeckM = 1.60f;

void reportCaptureFailure(const TrackingPipeline::TrackingFailure& failure) {
    const char* detail = TrackingPipeline::captureFailureDetailName(failure);
    std::fprintf(stderr, "[mdojoxr] Quest tracking capture failed: %s%s%s%s\n",
                 TrackingPipeline::captureFailureReasonName(failure.reason),
                 detail != nullptr ? " (" : "",
                 detail != nullptr ? detail : "",
                 detail != nullptr ? ")" : "");
}

void reportQuestRecovery(const QuestRecoveryResult& result,
                         const QuestPresentationRecovery& recovery) {
    if (result.progress == QuestRecoveryProgress::None) return;

    const char* progress = "failed";
    switch (result.progress) {
        case QuestRecoveryProgress::None: return;
        case QuestRecoveryProgress::ReconstructionPending:
            progress = "device-pending";
            break;
        case QuestRecoveryProgress::DeviceReconstructed:
            progress = "device-reconstructed";
            break;
        case QuestRecoveryProgress::RetryDeferred:
            progress = "retry-deferred";
            break;
        case QuestRecoveryProgress::Failed:
            progress = "failed";
            break;
    }

    const FrameReceipt& trigger = recovery.trigger();
    std::fprintf(
        result.progress == QuestRecoveryProgress::Failed ? stderr : stdout,
        "[mdojoxr] Quest recovery: %s attempt=%u/%u device=%llu "
        "trigger=%u resultKind=%s result=%d%s%s%s\n",
        progress,
        recovery.attempts(),
        QuestPresentationRecovery::kMaxReconstructionAttempts,
        static_cast<unsigned long long>(result.generation.device),
        static_cast<unsigned>(trigger.outcome),
        operationalResultKindName(result.xrResult ? OperationalResultKind::OpenXR
                                                 : OperationalResultKind::RecoveryResult),
        static_cast<int>(result.xrResult.value_or(static_cast<std::int32_t>(result.result))),
        result.detail.empty() ? "" : " detail=",
        result.detail.empty() ? "" : result.detail.c_str(),
        result.detail.truncated() ? " [diagnostic truncated]" : "");
}

void submitQuestHaptics(QuestPresentationRuntime& presentation,
                        const SessionReadView& session,
                        const TrackingFrame& tracking) {
    QuestHapticStep pulses;
    session.forEachPresentationCue([&](const PresentationCue& cue) {
        pulses.observe(cue.id);
    });
    // An admitted live session sample is NOT proof that both hands are
    // tracked. Never issue a physical pulse against an unavailable action.
    // Bound to one submission per hand for the whole accepted step.
    if (tracking.leftControllerTracked && pulses.left) {
        const auto& p = *pulses.left;
        presentation.applyHaptic(true, p.amplitude, p.durationSeconds, p.frequency);
    }
    if (tracking.rightControllerTracked && pulses.right) {
        const auto& p = *pulses.right;
        presentation.applyHaptic(false, p.amplitude, p.durationSeconds, p.frequency);
    }
}

}  // namespace

QuestRunLoop::QuestRunLoop(QuestRunLoopConfig config,
                           QuestHostLifecycle& host,
                           std::unique_ptr<QuestPresentationRuntime>& presentation,
                           QuestPresentationRecovery& presentationRecovery,
                           SessionExecution& sessionExecution,
                           audio::AudioEngine& audio)
    : m_config(config),
      m_host(host),
      m_presentation(presentation),
      m_presentationRecovery(presentationRecovery),
      m_sessionExecution(sessionExecution),
      m_audio(audio) {}

SessionRunResult QuestRunLoop::execute() {
    // Normal play retains explicitly requested-but-unreached capture evidence.
    // Only the diagnostic requests native readback, after its GPU window closes.
    SessionRunResult result(m_config.screenshotFrame, m_config.captureAfterSeconds != 0);
    if ((m_config.runSeconds != 0 && m_config.runSeconds != 7 && m_config.runSeconds != 30 && m_config.runSeconds != 60) ||
        (m_config.runSeconds == 7 && m_config.automatedTest) ||
        (m_config.captureAfterSeconds &&
         (!((m_config.runSeconds == 7 && m_config.captureAfterSeconds == 5) ||
            (m_config.runSeconds == 30 && m_config.captureAfterSeconds == 10)) || m_config.automatedTest ||
         !m_config.liveFrameTrace || m_config.screenshotFrame != 0 || m_config.screenshotPath.empty() ||
         m_config.liveTimingReportPath.empty() || m_config.captureAfterSeconds >= m_config.runSeconds))) {
        result.failHost(OperationalFailureStage::SessionExecution, "invalid Quest wall-time limit");
        return result;
    }
    if (!m_presentation) {
        result.failHost(
            OperationalFailureStage::SessionExecution, "presentation island unavailable");
        return result;
    }
    const ResolvedGraphicsQuality initialGraphics =
        m_presentation->recipe().generation.graphics;
    result.sceneAssets = m_presentation->sceneAssetStatus();
    result.graphicsQuality = makeGraphicsQualityControlSnapshot(initialGraphics);
    LoopState state(initialGraphics);
    if (m_config.frameTrace || m_config.liveFrameTrace) {
        if ((m_config.frameTrace && (!m_config.automatedTest || m_config.profileWindows > 5)) ||
            (m_config.liveFrameTrace && (m_config.automatedTest || m_config.frameTrace)) ||
            m_config.frameTracePath.empty()) {
            result.failHost(OperationalFailureStage::SessionExecution, "invalid frame trace configuration");
            return result;
        }
        state.frameTrace = std::make_unique<QuestFrameTrace>();
    }
    result.gfxProfile.configure(m_config.gfxProfile);
    result.gfxProfileSeries.configure(m_config.profileWindows);
    if (result.gfxProfile.enabled() && m_presentation) {
        result.gfxProfileMetadata = m_presentation->gfxProfileMetadata();
        if (m_config.automatedTest)
            result.gfxProfileMetadata.automationRunToken = m_config.automationRunToken;
        result.gfxProfileReportPublished = publishGfxProfileReport(
            m_config.gfxProfileReportPath, result.gfxProfile, result.gfxProfileMetadata);
    }
    const auto publishProfile = [&] {
        if (m_presentation && result.gfxProfile.terminal() &&
            !result.gfxProfileTerminalReportAttempted &&
            (!result.gfxProfileSeries.enabled() || result.gfxProfileSeries.terminal())) {
            const auto refresh = m_presentation->displayRefreshFacts();
            if (refresh.requestedHz != 0.0f) result.gfxProfileMetadata.xrDisplayRefresh = refresh;
        }
        publishTerminalGfxProfileReport(
            m_config.gfxProfileReportPath, result.gfxProfile, result.gfxProfileMetadata,
            result.gfxProfileTerminalReportAttempted, result.gfxProfileReportPublished,
            &result.gfxProfileSeries);
    };

    const auto runStart = std::chrono::steady_clock::now();
    const auto runDeadline = runStart + std::chrono::seconds(m_config.runSeconds);
    const auto automatedDeadline = runStart + std::chrono::seconds(m_config.profileWindows == 40 ? 900 : 120);
    try {
        while (!m_host.exitRequested()) {
            const auto now = std::chrono::steady_clock::now();
            const bool liveDeadline = (m_config.runSeconds == 7 || m_config.captureAfterSeconds != 0) && state.liveTiming.epoch &&
                state.liveTiming.elapsed(now) >= m_config.runSeconds;
            if (liveDeadline || (m_config.runSeconds != 0 && m_config.runSeconds != 7 && m_config.captureAfterSeconds == 0 && now >= runDeadline)) {
                result.terminationReason = SessionTerminationReason::WallTimeLimit;
                if (liveDeadline) state.liveTiming.endElapsedSeconds = state.liveTiming.elapsed(now);
                std::printf("[mdojoxr] Quest monotonic run limit %u seconds reached\n", m_config.runSeconds);
                break;
            }
            if (m_config.automatedTest && now > automatedDeadline) {
                result.failHost(OperationalFailureStage::SessionExecution,
                                "automated Quest test timed out waiting for native frames");
                break;
            }
            const bool continuing = executeOneStep(state, result);
            (void)result.screenshotEvidence.pollAsyncPublication();
            publishProfile();
            if (result.gfxProfileSeries.enabled() && result.gfxProfileSeries.terminal() &&
                !result.gfxProfileSeries.complete()) {
                result.failHost(OperationalFailureStage::SessionExecution, "profile series interrupted or unavailable");
                break;
            }
            if (!continuing) break;
        }
    } catch (const mgfx::vk::VulkanError& error) {
        result.failHost(
            OperationalFailureStage::SessionExecution, error.what(), nullptr,
            OperationalResultKind::Vulkan, static_cast<std::int32_t>(error.result()));
        std::fprintf(stderr, "[mdojoxr] Quest Vulkan failure during session: %s\n",
                     error.what());
    } catch (const mgfx::vk::XRError& error) {
        result.failHost(
            OperationalFailureStage::SessionExecution, error.what(), nullptr,
            OperationalResultKind::OpenXR, error.result());
        std::fprintf(stderr, "[mdojoxr] Quest OpenXR failure during session: %s\n",
                     error.what());
    }
    catch (const std::exception& error) {
        result.failHost(
            OperationalFailureStage::SessionExecution, error.what());
        std::fprintf(stderr, "[mdojoxr] Quest host failure during session: %s\n",
                     error.what());
    } catch (...) {
        result.failHost(
            OperationalFailureStage::SessionExecution, "unknown non-standard exception");
        std::fprintf(stderr, "[mdojoxr] unknown Quest host failure during session\n");
    }

    // Scope-exit frame closure may fail while unwinding an earlier exception.
    // Publish it only after the catch above has had first refusal on first cause.
    result.publishXRFrameFailure();
    if (result.xrFrameFailure) {
        std::fprintf(stderr, "[mdojoxr] Quest OpenXR frame failed at stage %u (%d)\n",
                     static_cast<unsigned>(result.xrFrameFailure->failureStage),
                     result.xrFrameFailure->nativeResult);
    }

    result.gfxProfile.finish();
    result.gfxProfileSeries.finish();
    publishProfile();
    // The completed receipt is a later snapshot, not a claim that the rate
    // stayed constant throughout every frame in the measured window.
    if (m_presentation) {
        const auto refresh = m_presentation->displayRefreshFacts();
        if (refresh.requestedHz != 0.0f) result.gfxProfileMetadata.xrDisplayRefresh = refresh;
    }
    if (state.frameTrace && !publishQuestFrameTrace(
            m_config.frameTracePath, *state.frameTrace, m_config.automationRunToken,
            m_config.liveFrameTrace)) {
        result.failHost(OperationalFailureStage::SessionExecution, "frame trace publication failed");
    }

    completeActiveRunTeardown(
        result, m_sessionExecution.sourceContinuity(), m_audio,
        state.graphicsQuality.snapshot(), m_presentation.get());
    if (m_config.captureAfterSeconds) {
        if (state.liveTiming.epoch && state.liveTiming.endElapsedSeconds < 0)
            state.liveTiming.endElapsedSeconds = state.liveTiming.elapsed(QuestLiveTiming::Clock::now());
        try {
            const nlohmann::json receipt = {
                {"schema", "mdojoxr.questLiveTiming.v1"},
                {"runToken", m_config.automationRunToken},
                {"clock", "steady-clock-seconds-since-first-confirmed-live-projection"},
                {"durationSeconds", m_config.runSeconds},
                {"captureAfterSeconds", m_config.captureAfterSeconds},
                {"firstProjectionStep", state.liveTiming.firstProjectionStep},
                {"captureStep", state.liveTiming.captureStep},
                {"captureElapsedSeconds", state.liveTiming.captureElapsedSeconds},
                {"captureSourceSeconds", state.liveTiming.captureSourceSeconds},
                {"captureDeckY", state.captureDeckY
                    ? nlohmann::json(*state.captureDeckY) : nlohmann::json(nullptr)},
                {"captureHeadHeightAboveDeckM", state.captureHeadHeightAboveDeckM
                    ? nlohmann::json(*state.captureHeadHeightAboveDeckM) : nlohmann::json(nullptr)},
                {"captureProjectionSubmitted", state.liveTiming.captureProjectionSubmitted},
                {"endElapsedSeconds", state.liveTiming.endElapsedSeconds},
                {"wallTimeLimitReached", result.terminationReason == SessionTerminationReason::WallTimeLimit},
                {"screenshotStatus", result.screenshotEvidence.statusName()},
                {"screenshotDetail", result.screenshotEvidence.detailName()}
            };
            if (!writeSidecarText(m_config.liveTimingReportPath, receipt.dump() + "\n"))
                result.failHost(OperationalFailureStage::SessionExecution, "live timing receipt publication failed");
        } catch (...) {
            result.failHost(OperationalFailureStage::SessionExecution, "live timing receipt publication failed");
        }
    }
    if (result.presentationRetirement.failed()) {
        // The active session already has its terminal reason. Teardown failure
        // is retained as process/review evidence without rewriting that reason.
        std::fprintf(stderr,
                     "[mdojoxr] Quest presentation retirement failed (%d)\n",
                     result.presentationRetirement.nativeResult);
    }
    return result;
}

bool QuestRunLoop::executeOneStep(LoopState& state, SessionRunResult& result) {
    QuestFrameTraceScope trace(state.frameTrace.get(), result.gfxProfile, result.gfxProfileSeries);
    // Native lifecycle has first refusal over another canonical sample.
    m_host.pollEvents(0);
    if (m_host.exitRequested()) return false;

    // A device-reconstruction fault is admitted only after the triggering
    // completed step resolves normal termination. Rebuild here, on the next
    // host boundary, after that step's QuestFrameScope has necessarily closed
    // its xrBeginFrame/xrEndFrame obligation. No canonical sample is attempted
    // while the presentation island or borrowed tracking target is absent.
    if (m_presentationRecovery.pending()) {
        result.gfxProfile.workloadChanged();
        result.gfxProfileSeries.interrupt();
        if (!m_presentationRecovery.retryReady()) {
            m_host.pollEvents(8);
            return !m_host.exitRequested();
        }

        HostPresentationTimingScope recoveryTiming(
            result.frameAttemptTimingStats, HostPresentationOperation::Recovery);
        const QuestRecoveryResult rebuilt =
            m_presentationRecovery.reconstruct(m_presentation);
        recoveryTiming.finish();
        reportQuestRecovery(rebuilt, m_presentationRecovery);
        if (rebuilt.progress == QuestRecoveryProgress::Failed) {
            result.failHost(
                OperationalFailureStage::PresentationRecovery, "reconstruction failed",
                rebuilt.detail.c_str(),
                rebuilt.xrResult ? OperationalResultKind::OpenXR
                                 : OperationalResultKind::RecoveryResult,
                rebuilt.xrResult.value_or(static_cast<std::int32_t>(rebuilt.result)));
            return false;
        }
        if (rebuilt.progress == QuestRecoveryProgress::RetryDeferred) {
            m_host.pollEvents(8);
            return !m_host.exitRequested();
        }
        if (rebuilt.progress == QuestRecoveryProgress::DeviceReconstructed) {
            if (!m_presentation) {
                result.failHost(
                    OperationalFailureStage::PresentationRecovery,
                    "reconstruction returned without a presentation island");
                return false;
            }
            result.sceneAssets = m_presentation->sceneAssetStatus();
            // New action objects may begin with buttons already held. Prime
            // the live-input edge latches from the first new sample instead of
            // manufacturing an X/Y quality toggle across XrSession replacement.
            state.graphicsInput.reset();
            state.exerciseSwitch.reset();
            state.threatAttention.reset();
            return true;
        }
    }

    if (!m_presentation) {
        result.failHost(
            OperationalFailureStage::SessionExecution, "presentation island unavailable");
        return false;
    }
    QuestPresentationRuntime& presentation = *m_presentation;
    if (auto* row = trace.row()) {
        row->device = presentation.generation().device;
        presentation.setFrameTraceEnabled(true);
    }

    // Quality replacement is intentionally serviced *before* xrWaitFrame /
    // xrBeginFrame. A button observed in canonical live input queues intent for
    // the next host boundary; expensive GPU retirement/candidate construction
    // never consumes the current compositor frame's timing budget.
    if (state.graphicsQuality.hasPending() && !presentation.retired()) {
        (void)serviceHostGraphicsQuality(
            state.graphicsQuality, presentation, result, "Quest ");
    }

    // Prepare the compositor frame *before* canonical capture. The borrowed XR
    // tracking source reads poses/actions from this exact frame transaction, so
    // tracking and stereo view location share the runtime's predicted display
    // time rather than creating a second XrSession or a second wait cadence.
    HostPresentationTimingScope xrBeginTiming(
        result.frameAttemptTimingStats, HostPresentationOperation::XrFrameBegin);
    QuestFrameScope xrFrame = presentation.beginFrame();
    std::optional<mgfx::vk::XRFrameReceipt> recoverableImageWait;
    // Record closure on every exit, including replay EOF, tracking failure and
    // exceptions. This guard owns evidence only; QuestFrameScope owns pairing.
    struct FrameCompletionEvidence {
        QuestFrameScope& frame;
        SessionRunResult& result;
        const std::optional<mgfx::vk::XRFrameReceipt>& recoverableImageWait;
        QuestFrameTraceScope& trace;
        int exceptions = std::uncaught_exceptions();
        ~FrameCompletionEvidence() noexcept {
            const auto completed = frame.finish();
            trace.observeXR(completed);
            if (!recoverableImageWait) {
                result.retainXRFrameFailure(completed);
                if (std::uncaught_exceptions() == exceptions) result.publishXRFrameFailure();
            }
        }
    } frameCompletionEvidence{xrFrame, result, recoverableImageWait, trace};
    xrBeginTiming.finish();
    const mgfx::vk::XRFrameReceipt xrReceipt = xrFrame.receipt();
    if (xrReceipt.failed()) {
        result.failHost(
            OperationalFailureStage::OpenXRFramePreparation, "OpenXR frame preparation failed",
            nullptr, OperationalResultKind::OpenXR, xrReceipt.nativeResult,
            static_cast<std::uint32_t>(xrReceipt.failureStage));
        std::fprintf(stderr,
                     "[mdojoxr] OpenXR frame preparation failed at stage %u (%d)\n",
                     static_cast<unsigned>(xrReceipt.failureStage),
                     xrReceipt.nativeResult);
        return false;
    }
    if (xrReceipt.sessionEnded()) {
        result.terminationReason = SessionTerminationReason::WindowClosed;
        return false;
    }
    if (!xrFrame.frameBegun()) {
        // READY/STOPPING/IDLE transitions are normal OpenXR lifecycle states.
        // They are presentation suspension, not synthetic gameplay time. Give
        // Android a bounded blocking poll to avoid busy-spinning while paused.
        // Re-prime even after a short suspension: buttons may have changed
        // while this host admitted no samples, regardless of the clock gap.
        state.graphicsInput.reset();
        result.presentation.observePresentationSuspension();
        result.gfxProfile.interrupt();
        result.gfxProfileSeries.interrupt();
        m_host.pollEvents(8);
        return !m_host.exitRequested();
    }

    // Use the same transport-neutral step-admission transaction as desktop.
    // OpenXR predictedDisplayTime remains embedded in the live tracking sample
    // as source provenance; this process-local monotonic value (or synthetic
    // 72 Hz step in automatedTest mode) drives portable simulation time.
    const std::optional<double> overrideSourceTime = m_config.automatedTest
        ? std::optional<double>(static_cast<double>(m_sessionExecution.completedSteps()) / 72.0)
        : std::nullopt;
    if (auto* row = trace.row()) QuestFrameTraceScope::mark(row->sessionBegin);
    const std::optional<AdmittedHostStep> admittedStep = admitHostStep(
        m_sessionExecution, state.stepClock, result, overrideSourceTime,
        [](const TrackingPipeline::TrackingFailure& failure) {
            reportCaptureFailure(failure);
        },
        [this](const TrackingPipeline::TrackingEnd& end) {
            std::printf("[mdojoxr] Quest replay source ended after %u frames (%s)\n",
                        m_sessionExecution.completedSteps(),
                        TrackingPipeline::captureEndReasonName(end.reason));
        });
    if (auto* row = trace.row()) QuestFrameTraceScope::mark(row->sessionEnd);
    if (!admittedStep.has_value()) {
        return false;
    }

    const RunStepClockSample& stepClockSample = admittedStep->clockSample;
    const SessionExecution::CompletedStep& runStep = admittedStep->completed;
    if (auto* row = trace.row()) row->completedStep = runStep.completedStepCount;
    const TrackingPipeline::TrackingSample& capture = runStep.capture;
    const bool recordingFailedAfterCapture = runStep.recordingFailedAfterCapture;

    // Audio plus temporal visual histories now use the same host-neutral
    // projection transaction as desktop. Replay may therefore be audible while
    // physical haptics remain a Quest/live-input projection below.
    const SessionPresentationFrame projection =
        prepareDojoFramePresentation(state.sessionPresentation, runStep, m_audio);
    const TrackingFrame& tracking = projection.tracking;
    const CompletedSessionStep& completed = projection.completed;
    const SessionReadView& sessionView = projection.session;
    const bool continuousTracking = !completed.kinematicContinuityBroken &&
                                    !runStep.transition.resetPresentationHistory;
    state.xrViewPolicy.xrWorldFromTracking = sessionView.worldFromTracking;
    // Basic places its room and gameplay in the same frozen, gravity-aligned frame.
    const auto& worldFromAuthored = sessionView.basicPlayer.worldFromAuthored;
    const float worldFloorY = room01sTargetFloorWorldY(worldFromAuthored);
    const bool automatedRun = m_config.automatedTest || m_config.liveFrameTrace ||
                              m_config.runSeconds != 0;
    const auto& cameraRecipe = presentation.recipe();
    const bool useDefaultPose = !cameraRecipe.spatialDiagnosticView ||
        completed.sourceElapsedSeconds < cameraRecipe.diagnosticHeadYawStartSeconds;

    if (capture.live &&
        tracking.sourceKind == static_cast<std::uint8_t>(TrackingSourceKind::LiveXR)) {
        submitQuestHaptics(presentation, sessionView, tracking);
    }

    // Every accepted gameplay step updates host-local warning attention, even
    // when XR requests no projection layer. Source discontinuities clear it.
    (void)state.threatAttention.observe(
        sessionView, tracking, completed.sourceElapsedSeconds,
        continuousTracking,
        recordingFailedAfterCapture);

    // Target identity comes from the accepted step, even when XR requests no
    // render layer. Reaching it must close scheduled capture admission now.
    const bool shouldRender = xrFrame.shouldRender();
    const bool captureReady = m_config.automatedTest && prepareQuestScreenshotCapture(
        result.screenshotEvidence, m_config.screenshotFrame, runStep.completedStepCount,
        shouldRender, result.gfxProfile.completeWithAvailableSamples(),
        !result.gfxProfileSeries.enabled() || result.gfxProfileSeries.complete());
    const bool liveInput = capture.live &&
        tracking.sourceKind == static_cast<std::uint8_t>(TrackingSourceKind::LiveXR);
    bool captureRequestedThisStep = false;
    std::optional<float> cameraHeadHeightAboveDeckM;
    std::optional<FrameReceipt> frameReceipt;
    if (shouldRender) {
        if (m_config.automatedTest)
            presentation.setDiagnosticViewTime(completed.sourceElapsedSeconds);
        if (automatedRun && useDefaultPose && std::isfinite(worldFloorY)) {
            // The runtime can supply valid stereo views even when the table
            // setup has no fully tracked gameplay head sample. Use the same
            // predicted display time as rendering and shift both eyes together.
            // Canonical tracking and OpenXR submission poses remain unmodified.
            std::array<mgfx::vk::XRSwapchain::ViewPose, 2> eyes{};
            std::uint32_t eyeCount = 0;
            auto* compositor = presentation.frameLoop().xrCompositor();
            if (compositor && compositor->locateViews(eyes, eyeCount) && eyeCount == eyes.size()) {
                const auto& left = eyes[0].position;
                const auto& right = eyes[1].position;
                const glm::vec4 center(
                    (left[0] + right[0]) * 0.5f,
                    (left[1] + right[1]) * 0.5f,
                    (left[2] + right[2]) * 0.5f, 1.0f);
                auto& worldFromTracking = state.xrViewPolicy.xrWorldFromTracking;
                const float headY = (worldFromTracking * center).y;
                if (std::isfinite(headY)) {
                    worldFromTracking[3].y += worldFloorY + kQuestAutomatedHeadHeightAboveDeckM - headY;
                    cameraHeadHeightAboveDeckM = (worldFromTracking * center).y - worldFloorY;
                }
            }
        }
        if (m_config.captureAfterSeconds && liveInput && cameraHeadHeightAboveDeckM &&
            state.liveTiming.selectCapture(runStep.completedStepCount, QuestLiveTiming::Clock::now(),
                                           m_config.captureAfterSeconds, m_config.runSeconds,
                                           completed.sourceElapsedSeconds)) {
            if (!result.screenshotEvidence.selectTargetFrame(runStep.completedStepCount)) {
                result.failHost(OperationalFailureStage::SessionExecution, "live timed capture target selection failed");
                return false;
            }
            captureRequestedThisStep = requestScreenshotCapture(
                presentation.frameLoop(), result.screenshotEvidence,
                static_cast<int>(runStep.completedStepCount), runStep.completedStepCount - 1u,
                m_config.screenshotPath, presentation.captureStamp(), static_cast<float>(completed.sourceElapsedSeconds));
            if (captureRequestedThisStep) {
                if (auto* row = trace.row()) QuestFrameTraceScope::mark(row->captureRequest);
            }
        }
        if (m_config.automatedTest) {
            // Gameplay steps can outpace retired submissions. Never infer
            // readback exclusion from the requested step number alone.
            // Check the cheap target fact before constructing asset/style
            // capture provenance; non-target frames need none of those copies.
            if (captureReady) {
                captureRequestedThisStep = requestScreenshotCapture(
                    presentation.frameLoop(), result.screenshotEvidence,
                    m_config.screenshotFrame, runStep.completedStepCount - 1u,
                    m_config.screenshotPath, presentation.captureStamp(), static_cast<float>(completed.sourceElapsedSeconds));
                if (captureRequestedThisStep) {
                    if (auto* row = trace.row()) QuestFrameTraceScope::mark(row->captureRequest);
                    result.automationCaptureAfterProfileWindow =
                        result.screenshotEvidence.awaitingCompletion();
                }
            }
        }
        // Normal headset play shows only health and energy.
        const QuestHudComposition questHud = composeQuestMinimalHud(sessionView);
        try {
            if (auto* row = trace.row()) QuestFrameTraceScope::mark(row->renderBegin);
            frameReceipt = presentation.renderFrame(
                state.xrViewPolicy, static_cast<float>(completed.sourceElapsedSeconds),
                [&](mgfx::Drawable& draw,
                    const DojoGameplayDrawResources& gameplayDraw) {
                    if (captureRequestedThisStep)
                        result.screenshotEvidence.bindRoom03B2RenderedTime(
                            runStep.completedStepCount, draw.precisePresentationTimeSeconds(),
                            draw.presentationTimeSeconds());
                    applyDojoPresentationSlice(draw, gameplayDraw, projection,
                                               state.sessionPresentation, worldFloorY);
                    const auto hudExtent = presentation.hudOutputExtent();
                    drawQuestHud(draw, questHud, hudExtent.width, hudExtent.height,
                        [&](std::string_view text) {
                            return presentation.hudTextHorizontalBounds(text);
                        }, completed.sourceElapsedSeconds);
                }, worldFromAuthored);
        } catch (const mgfx::vk::XRError& error) {
            const auto failed = xrFrame.receipt();
            if (!questImageWaitNeedsReconstruction(failed) || error.result() != failed.nativeResult ||
                presentation.frameLoop().queueSubmissionAccepted()) throw;
            // The session step above already committed. Never replay it; only
            // the failed renderer/XrSession island is eligible for replacement.
            recoverableImageWait = failed;
            frameReceipt = makeFrameReceipt(presentation.frameLoop(),
                mgfx::vk::FrameOutcome::SkippedPresentationUnavailable,
                presentation.generation(), presentation.generation());
        }
        if (auto* row = trace.row()) QuestFrameTraceScope::mark(row->renderEnd);
        trace.observeRenderer(frameReceipt->timing);
        // A readback belongs to this accepted simulation step. If the renderer
        // skipped its submission, retire the one-shot request before a later
        // frame can inherit it, exactly as on the desktop host.
        reconcileScreenshotCapture(
            presentation.frameLoop(), result.screenshotEvidence,
            captureRequestedThisStep, frameReceipt->outcome);
        (void)result.screenshotEvidence.pollAsyncPublication();
    }
    // Rendered frames may already be closed by FrameLoop. Finish idempotently
    // here as well so zero-layer frames have an observable final native result.
    // Completed canonical/session facts remain valid regardless of that result.
    const mgfx::vk::XRFrameReceipt completedXRFrame = xrFrame.finish();
    const bool confirmedLiveProjection = liveInput && completedXRFrame.projectionSubmitted &&
        !completedXRFrame.failed() && frameReceipt && frameReceipt->queueSubmissionAccepted;
    if ((m_config.runSeconds == 7 || m_config.captureAfterSeconds != 0) && confirmedLiveProjection)
        state.liveTiming.observeProjection(runStep.completedStepCount, QuestLiveTiming::Clock::now());
    if (captureRequestedThisStep && m_config.captureAfterSeconds) {
        state.liveTiming.captureProjectionSubmitted = confirmedLiveProjection;
        state.captureDeckY = worldFloorY;
        state.captureHeadHeightAboveDeckM = cameraHeadHeightAboveDeckM;
        if (!confirmedLiveProjection) {
            result.failHost(OperationalFailureStage::SessionExecution, "timed capture did not submit a live XR projection");
            return false;
        }
    }
    if (!recoverableImageWait) {
        result.retainXRFrameFailure(completedXRFrame);
        result.publishXRFrameFailure();
    }
    noteAcceptedStep(frameReceipt, stepClockSample, result);
    if (frameReceipt)
        result.gfxProfileSeries.observe(frameReceipt->timing, frameReceipt->beginGeneration.device);
    else
        result.gfxProfileSeries.interrupt();

    // Resolve durable run policy before acting on presentation recovery. If
    // this exact accepted sample already completed the requested run, there is
    // no next frame that needs a reconstructed graphics/XrSession island. This
    // mirrors desktop and prevents transport state from rewriting the semantic
    // terminal reason of already-accepted session truth.
    if (const std::optional<SessionTerminationReason> stop =
            resolveRunTermination(m_config.termination, runStep.terminationFacts())) {
        result.terminationReason = *stop;
        reportHostTermination(*stop, m_config.termination,
                              runStep.completedStepCount, nullptr, true);
        return false;
    }

    // Admit a whole-island reconstruction only for a continuing run. The
    // transaction freezes the current effective recipe now but performs no
    // lifetime mutation until the next host iteration, after `xrFrame` has
    // closed. The completed durable step above is never replayed.
    if (frameReceipt &&
        (mgfx::vk::frameOutcomeRequiresHostRecovery(frameReceipt->outcome) || recoverableImageWait)) {
        HostPresentationTimingScope recoveryTiming(
            result.frameAttemptTimingStats, HostPresentationOperation::Recovery);
        const QuestRecoveryResult admitted =
            m_presentationRecovery.begin(*frameReceipt, presentation, recoverableImageWait);
        recoveryTiming.finish();
        reportQuestRecovery(admitted, m_presentationRecovery);
        if (admitted.progress == QuestRecoveryProgress::Failed) {
            return routePresentationStepFailure(
                result, PresentationStepFailure::RecoveryAdmissionFailed,
                admitted.detail.c_str(), static_cast<std::int32_t>(admitted.result));
        }
        if (admitted.progress != QuestRecoveryProgress::ReconstructionPending) {
            return routePresentationStepFailure(
                result, PresentationStepFailure::RecoveryNotScheduled);
        }
        return true;
    }

    // A native frame failure cannot silently become the next ordinary skipped
    // frame. Durable termination and an already-required Vulkan reconstruction
    // above retain priority; neither is reinterpreted by this transport result.
    if (completedXRFrame.failed()) {
        result.failHost(
            OperationalFailureStage::SessionExecution, "OpenXR frame failed",
            nullptr, OperationalResultKind::OpenXR, completedXRFrame.nativeResult,
            static_cast<std::uint32_t>(completedXRFrame.failureStage));
        return false;
    }

    // Quest graphics controls are a live host projection, not replay authority.
    // Recorded/replayed button bits remain raw evidence only and cannot mutate
    // current presentation policy. On Touch controllers: left X toggles
    // Low/High detail and left Y toggles Mobile/Desktop profile. Intent is
    // accepted only after this step is known to continue, then serviced before
    // the *next* xrWaitFrame/xrBeginFrame boundary.
    const QuestGraphicsIntent graphicsIntent = state.graphicsInput.observe(
        tracking, capture.live, continuousTracking);
    if (graphicsIntent.toggleDetail || graphicsIntent.toggleProfile) {
        const ResolvedGraphicsQuality requested = applyGraphicsQualityToggles(
            state.graphicsQuality.requested(),
            graphicsIntent.toggleDetail, graphicsIntent.toggleProfile);
        if (state.graphicsQuality.requestLatest(requested)) {
            const std::string_view requestedName = graphicsSelectionName(
                requested.profile, requested.detail);
            std::printf(
                "[mdojoxr] Quest graphics request #%llu queued: %.*s "
                "(left %s%s; applies at next XR host boundary)\n",
                static_cast<unsigned long long>(
                    state.graphicsQuality.snapshot().requestSerial),
                static_cast<int>(requestedName.size()), requestedName.data(),
                graphicsIntent.toggleDetail ? "X" : "",
                graphicsIntent.toggleProfile ? (graphicsIntent.toggleDetail ? "+Y" : "Y") : "");
        }
    }

    // Exercise selection is host input *after* an accepted, continuing sample,
    // exactly like graphics intent above. The single durable Basic mode owns
    // queueing, safe commit, block accounting and arena reset on a later step.
    // The A action does not overlap Quest left X/Y quality or right B guided
    // calibration. Unsupported/untracked inputs simply cannot form the hold.
    if (const std::optional<BasicTrainingPolicy> requested =
            state.exerciseSwitch.observe(
                tracking, sessionView.basicTraining, completed.sourceElapsedSeconds,
                capture.live,
                continuousTracking,
                recordingFailedAfterCapture,
                sessionView.basicPlayer.recovering,
                sessionView.basicPlayer.interactionPaused)) {
        const BasicTrainingRequest receipt =
            m_sessionExecution.requestBasicTraining(*requested);
        state.exerciseSwitch.noteRequest(
            receipt, requested->exercise, completed.sourceElapsedSeconds);
        std::printf(
            "[mdojoxr] Quest live exercise request: %s -> %s (%s)\n",
            basicExerciseName(sessionView.basicTraining.policy.exercise),
            basicExerciseName(requested->exercise),
            basicTrainingRequestName(receipt));
    }

    return true;
}

}  // namespace mdojo
