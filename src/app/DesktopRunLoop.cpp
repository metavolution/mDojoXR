#include "app/DesktopRunLoop.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <exception>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>

#include <GLFW/glfw3.h>
#include <nlohmann/json.hpp>

#include "app/ActiveRunTeardown.h"
#include "app/AmbientProbePolicy.h"
#include "app/DesktopHostStep.h"
#include "app/DesktopPlayerView.h"
#include "app/DesktopPresentationRecovery.h"
#include "app/DesktopPresentationRuntime.h"
#include "app/GraphicsQualityControl.h"
#include "app/RunStepClock.h"
#include "app/SessionPresentationState.h"
#include "app/PresentationRecoveryNotice.h"
#include "app/RunTermination.h"
#include "app/ScreenshotCapture.h"
#include "app/SessionExecution.h"
#include "app/SessionHostPresentation.h"
#include "app/SessionHostStep.h"
#include "app/TrackingRecoveryNotice.h"
#include "app/TrackingTransitionNotice.h"
#include "audio/AudioEngine.h"
#include "mgfx/Engine.h"
#include "mgfx/Drawable.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Window.h"
#include "persistence/SidecarFile.h"
#include "render/DojoGameplayDraw.h"
#include "render/DojoHudDraw.h"
#include "render/RoomIdentityHud.h"
#include "render/MovementCoachingPolicy.h"
#include "render/DojoSceneLayout.h"
#include "session/SessionReadView.h"
#include "tracking/DesktopInputState.h"
#include "tracking/TrackingPipeline.h"
#include "training/TrainingFocus.h"

namespace mdojo {
namespace {

struct DesktopPointerActivation {
    bool engaged = false;
    bool hasBaseline = false;
    double baselineX = 0.0;
    double baselineY = 0.0;
    int framebufferWidth = -1;
    int framebufferHeight = -1;
    int windowWidth = 0;
    int windowHeight = 0;

    void observe(double x, double y, bool focused) {
        if (engaged) return;
        if (!focused || !std::isfinite(x) || !std::isfinite(y)) {
            hasBaseline = false;
            return;
        }
        if (!hasBaseline) {
            baselineX = x;
            baselineY = y;
            hasBaseline = true;
            return;
        }
        // Compare with the original baseline, so slow deliberate movement
        // also takes control. An inherited cursor position is never input.
        const double dx = x - baselineX;
        const double dy = y - baselineY;
        engaged = dx * dx + dy * dy > 4.0;
    }
};

// GLFW is intentionally flattened at the app boundary. The tracking layer sees
// a small platform-neutral value and therefore remains reusable by replay/mock/
// XR hosts. Cache window-coordinate dimensions until the framebuffer changes;
// cursor positions use window units, which can differ from framebuffer pixels.
DesktopInputState readDesktopInput(GLFWwindow* window, int width, int height,
                                  DesktopPointerActivation& pointer) {
    DesktopInputState input;

    if (pointer.framebufferWidth != width || pointer.framebufferHeight != height) {
        glfwGetWindowSize(window, &pointer.windowWidth, &pointer.windowHeight);
        pointer.framebufferWidth = width;
        pointer.framebufferHeight = height;
        pointer.hasBaseline = false;
    }

    double cursorX = 0.0;
    double cursorY = 0.0;
    glfwGetCursorPos(window, &cursorX, &cursorY);
    if (pointer.windowWidth > 0 && pointer.windowHeight > 0) {
        input.aimX = std::clamp(static_cast<float>(cursorX / pointer.windowWidth) * 2.0f - 1.0f,
                                -1.0f, 1.0f);
        input.aimY = std::clamp(1.0f - static_cast<float>(cursorY / pointer.windowHeight) * 2.0f,
                                -1.0f, 1.0f);
    }

    input.swing = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
    input.autoSwing = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_MIDDLE) == GLFW_PRESS;
    input.block = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS;
    const bool focused = glfwGetWindowAttrib(window, GLFW_FOCUSED) == GLFW_TRUE;
    pointer.observe(cursorX, cursorY, focused && width > 0 && height > 0);
    if (focused && (input.swing || input.autoSwing || input.block)) pointer.engaged = true;
    input.aimEngaged = pointer.engaged;

    const auto key = [window](int code) {
        return glfwGetKey(window, code) == GLFW_PRESS ? 1.0f : 0.0f;
    };
    input.moveX = key(GLFW_KEY_D) - key(GLFW_KEY_A);
    input.moveY = key(GLFW_KEY_E) - key(GLFW_KEY_Q);
    input.moveZ = key(GLFW_KEY_W) - key(GLFW_KEY_S);
    input.offHandGuard = key(GLFW_KEY_F) > 0.0f;

    if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS) {
        glfwSetWindowShouldClose(window, GLFW_TRUE);
    }
    return input;
}

[[nodiscard]] bool keyPressedEdge(GLFWwindow* window, int key, bool& wasDown) {
    const bool down = glfwGetKey(window, key) == GLFW_PRESS;
    const bool pressed = down && !wasDown;
    wasDown = down;
    return pressed;
}

template <typename T>
bool changed(T& previous, T current) {
    if (current == previous) return false;
    previous = current;
    return true;
}

}  // namespace

struct DesktopRunLoop::LoopState {
    LoopState(const DojoSceneAssetStatus& initialSceneAssets,
              ResolvedGraphicsQuality initialGraphics,
              DesktopSequenceMode initialDesktopSequence)
        : graphicsQuality(initialGraphics),
          desktopSequence(initialDesktopSequence) {
        const DojoPreviewCamera preview = dojoPreviewCamera();
        camera.eye = preview.eye;
        camera.target = preview.target;
        camera.fovYRad = preview.fovYRad;
        refreshSceneAssets(initialSceneAssets);
    }

    void refreshSceneAssets(const DojoSceneAssetStatus& status) noexcept {
        sceneAssetFallback = dojoSceneAssetStatusHasFallback(status);
        if (!formatDojoSceneAssetStatus(status, sceneAssetBanner,
                                        sizeof(sceneAssetBanner))) {
            sceneAssetBanner[0] = '\0';
        }
    }

    SessionPresentationState sessionPresentation;
    RunStepClock stepClock;
    DesktopTimedTest timedTest;
    GraphicsQualityControl graphicsQuality;
    bool graphicsDetailKeyWasDown = false;
    bool graphicsProfileKeyWasDown = false;
    DesktopSequenceMode desktopSequence = DesktopSequenceMode::Off;
    bool desktopSequenceKeyWasDown = false;
    std::optional<double> desktopDemoStartedAt;
    DesktopPointerActivation desktopPointer;

    PresentationRecoveryNotice presentationRecoveryNotice;
    DesktopPresentationRecovery desktopRecovery;
    TrackingRecoveryNotice trackingRecoveryNotice;
    TrackingTransitionNotice trackingTransitionNotice;

    mgfx::Camera camera{};
    char sceneAssetBanner[64] = {};
    bool sceneAssetFallback = false;
    bool resizeSmokeRequested = false;

    std::uint32_t lastScore = 0;
    std::uint32_t lastHitsTaken = 0;
    std::uint32_t lastCombo = 0;
    std::uint32_t lastBestCombo = 0;

};

DesktopRunLoop::DesktopRunLoop(DesktopRunLoopConfig config,
                               mgfx::vk::Window& hostWindow,
                               std::unique_ptr<DesktopPresentationRuntime>& presentation,
                               SessionExecution& sessionExecution,
                               audio::AudioEngine& audio)
    : m_config(config),
      m_hostWindow(hostWindow),
      m_presentation(presentation),
      m_sessionExecution(sessionExecution),
      m_audio(audio) {}

SessionRunResult DesktopRunLoop::execute() {
    SessionRunResult result(m_config.screenshotFrame, m_config.testDurationSeconds > 0);
    result.desktopTimedTest.enabled = m_config.testDurationSeconds > 0;
    result.desktopTimedTest.durationSeconds = m_config.testDurationSeconds;
    result.desktopTimedTest.captureAfterSeconds = m_config.testCaptureAfterSeconds;
    const ResolvedGraphicsQuality initialGraphics = m_presentation
        ? m_presentation->recipe().generation.graphics
        : resolveGraphicsQuality(GraphicsProfile::Desktop, GraphicsDetail::High);
    result.graphicsQuality = makeGraphicsQualityControlSnapshot(initialGraphics);
    if (m_presentation) result.sceneAssets = m_presentation->sceneAssetStatus();
    LoopState state(result.sceneAssets, initialGraphics, m_config.desktopSequence);
    result.gfxProfile.configure(m_config.gfxProfile);
    if (result.gfxProfile.enabled() && m_presentation) {
        result.gfxProfileMetadata = m_presentation->gfxProfileMetadata();
        if (m_config.basicGame &&
            m_config.desktopSequence != DesktopSequenceMode::Off) {
            result.gfxProfileMetadata.desktopWorkloadControl =
                desktopSequenceWorkloadControl(m_config.desktopSequence);
        }
        result.gfxProfileReportPublished = publishGfxProfileReport(
            m_config.gfxProfileReportPath, result.gfxProfile, result.gfxProfileMetadata);
    }
    const auto publishProfile = [&] {
        publishTerminalGfxProfileReport(
            m_config.gfxProfileReportPath, result.gfxProfile, result.gfxProfileMetadata,
            result.gfxProfileTerminalReportAttempted, result.gfxProfileReportPublished);
    };

    if (m_config.basicGame && m_config.desktopSequence != DesktopSequenceMode::Off) {
        const auto workload = desktopSequenceWorkloadControl(m_config.desktopSequence);
        std::printf("[mdojoxr] desktop workload: %.*s\n",
                    static_cast<int>(workload.size()), workload.data());
    }

    try {
        while (!m_hostWindow.shouldClose()) {
            const bool continuing = executeOneStep(state, result);
            (void)result.screenshotEvidence.pollAsyncPublication();
            publishProfile();
            if (!continuing) break;
        }
    } catch (const mgfx::vk::VulkanError& error) {
        result.failHost(OperationalFailureStage::SessionExecution, error.what(), nullptr,
                        OperationalResultKind::Vulkan, static_cast<std::int32_t>(error.result()));
        std::fprintf(stderr, "[mdojoxr] Vulkan failure during session: %s\n", error.what());
    }
    catch (const std::exception& error) {
        // Once an active run exists, a host exception is a terminal *run*
        // outcome, not a startup exception. Canonical/session evidence already
        // accepted before the fault remains finalizable by DojoApp.
        result.failHost(OperationalFailureStage::SessionExecution, error.what());
        std::fprintf(stderr, "[mdojoxr] host failure during session: %s\n", error.what());
    } catch (...) {
        // Preserve the same finalization guarantee even for a non-standard
        // exception. We intentionally do not attempt to reinterpret the fault;
        // accepted evidence stays authoritative and the process exits failed.
        result.failHost(OperationalFailureStage::SessionExecution, "unknown non-standard exception");
        std::fprintf(stderr, "[mdojoxr] unknown host failure during session\n");
    }

    state.timedTest.finish(result.desktopTimedTest, DesktopTimedTest::Clock::now());
    result.gfxProfile.finish();
    publishProfile();

    // This is a separate whole-generation CPU recording receipt, not a GPU
    // window count. Copy while the current presentation generation is live;
    // replaced generations and recorded-but-unsubmitted work are not merged.
    if (result.gfxProfile.enabled() && m_presentation && !m_presentation->retired() &&
        !m_config.gfxProfileReportPath.empty()) {
        const auto counts = m_presentation->meshDrawCommandCounts();
        if (counts.known) {
            try {
                const nlohmann::json receipt = {
                    {"schema", "mdojoxr.desktop-mesh-recorded-command-counts.v1"},
                    {"scope", "current-renderer-generation-including-shadow-and-view-passes"},
                    {"deviceGeneration", m_presentation->generation().device},
                    {"qualityGeneration", m_presentation->qualityGeneration()},
                    {"directCalls", counts.directCalls},
                    {"indirectCalls", counts.indirectCalls},
                    {"indirectPackets", counts.indirectPackets},
                    {"limits", "whole-generation CPU recorded commands; excludes sky/text/post; "
                               "not a profile-window, accepted-submission or GPU-execution count"},
                };
                const std::string path = m_config.gfxProfileReportPath + ".mesh-commands.json";
                if (!writeSidecarText(path, receipt.dump() + "\n"))
                    std::fprintf(stderr, "[mdojoxr] desktop mesh command receipt publication failed\n");
            } catch (...) {
                std::fprintf(stderr, "[mdojoxr] desktop mesh command receipt publication failed\n");
            }
        }
    }

    completeActiveRunTeardown(
        result, m_sessionExecution.sourceContinuity(), m_audio,
        state.graphicsQuality.snapshot(), m_presentation.get());
    result.effectiveMeshAmbientProbe = resolveAmbientProbe(
        m_config.ambientProbe, result.graphicsQuality.effective);

    if (result.presentationRetirement.failed()) {
        std::fprintf(stderr,
                     "[mdojoxr] desktop presentation retirement failed (%d)\n",
                     result.presentationRetirement.nativeResult);
    }
    return result;
}

bool DesktopRunLoop::executeOneStep(LoopState& state, SessionRunResult& result) {
    using namespace mgfx;

    // ── Host admission ────────────────────────────────────────────────────
    // Native events are polled exactly once before accepting another source
    // sample. A close request therefore cannot admit a hidden extra domain step.
    m_hostWindow.pollEvents();
    if (m_config.desktopInputEnabled && glfwGetKey(m_hostWindow.glfw(), GLFW_KEY_ESCAPE) == GLFW_PRESS) {
        glfwSetWindowShouldClose(m_hostWindow.glfw(), GLFW_TRUE);
    }
    if (m_hostWindow.shouldClose()) return false;

    const auto hostStepStarted = std::chrono::steady_clock::now();
    if (result.desktopTimedTest.enabled) {
        if (state.timedTest.startupExpired(hostStepStarted)) {
            result.failHost(OperationalFailureStage::SessionExecution,
                            "timed test presentation startup deadline exceeded");
            return false;
        }
        if (state.timedTest.durationReached(result.desktopTimedTest, hostStepStarted)) {
            result.terminationReason = SessionTerminationReason::WallTimeLimit;
            return false;
        }
    }
    const bool presentationAvailable =
        m_presentation && !m_presentation->retired() && !state.desktopRecovery.pending();

    // Public graphics controls are app-owned intent, not gameplay input. F9
    // changes fidelity inside the current device envelope; F10 changes the
    // envelope while preserving Low/High. Rising-edge admission prevents a
    // held key from constructing repeated renderer generations. Multiple
    // requests before service are coalesced by GraphicsQualityControl.
    const bool toggleGraphicsDetail = m_config.desktopInputEnabled && keyPressedEdge(
        m_hostWindow.glfw(), GLFW_KEY_F9, state.graphicsDetailKeyWasDown);
    const bool toggleGraphicsProfile = m_config.desktopInputEnabled && keyPressedEdge(
        m_hostWindow.glfw(), GLFW_KEY_F10, state.graphicsProfileKeyWasDown);
    if (toggleGraphicsDetail || toggleGraphicsProfile) {
        const ResolvedGraphicsQuality requested = applyGraphicsQualityToggles(
            state.graphicsQuality.requested(),
            toggleGraphicsDetail,
            toggleGraphicsProfile);
        if (state.graphicsQuality.requestLatest(requested)) {
            std::printf("[mdojoxr] graphics request #%llu: %.*s\n",
                        static_cast<unsigned long long>(
                            state.graphicsQuality.snapshot().requestSerial),
                        static_cast<int>(graphicsSelectionName(
                            requested.profile, requested.detail).size()),
                        graphicsSelectionName(requested.profile, requested.detail).data());
        }
    }

    if (presentationAvailable && state.graphicsQuality.hasPending()) {
        const std::optional<GraphicsQualityTransitionReceipt> transition =
            serviceHostGraphicsQuality(state.graphicsQuality, *m_presentation, result);
        if (transition && transition->effectiveChanged()) {
            state.refreshSceneAssets(result.sceneAssets);
        }
    }

    const std::uint32_t completedBeforeStep = m_sessionExecution.completedSteps();
    const std::uint64_t nextStepNumber =
        static_cast<std::uint64_t>(completedBeforeStep) + 1u;

    // Optional resize injection is presentation policy only. It exercises the
    // real OS -> swapchain -> target-generation route without creating a fake
    // tracking sample or altering session time.
    if (!state.resizeSmokeRequested && m_config.resizeSmokeFrame > 0 &&
        nextStepNumber == static_cast<std::uint64_t>(m_config.resizeSmokeFrame)) {
        const auto [hostWidth, hostHeight] = m_hostWindow.framebufferSize();
        const VkExtent2D currentExtent = presentationAvailable
            ? m_presentation->swapchain().extent()
            : VkExtent2D{
                  hostWidth > 0 ? static_cast<std::uint32_t>(hostWidth) : 0u,
                  hostHeight > 0 ? static_cast<std::uint32_t>(hostHeight) : 0u};
        const int resizeWidth = currentExtent.width == 960 ? 1024 : 960;
        const int resizeHeight = currentExtent.height == 540 ? 576 : 540;
        m_hostWindow.requestResize(resizeWidth, resizeHeight);
        state.resizeSmokeRequested = true;
        std::printf("[mdojoxr] resize smoke requested: %ux%u -> %dx%d before frame %d\n",
                    currentExtent.width, currentExtent.height, resizeWidth, resizeHeight,
                    m_config.resizeSmokeFrame);
    }

    // One tentative host-time offer drives both live demo intent and tracking
    // integration. Admission commits it only after an authoritative step exists.
    const RunStepClockSample offeredClock = state.stepClock.sample();
    if (m_config.basicGame) {
        if (m_config.desktopInputEnabled && state.desktopSequence != DesktopSequenceMode::Benchmark &&
            keyPressedEdge(m_hostWindow.glfw(), GLFW_KEY_F8,
                           state.desktopSequenceKeyWasDown)) {
            state.desktopSequence =
                (state.desktopSequence == DesktopSequenceMode::BasicDemo)
                    ? DesktopSequenceMode::Off
                    : DesktopSequenceMode::BasicDemo;
            state.desktopDemoStartedAt.reset();
            result.gfxProfile.workloadChanged();
            const std::string_view seqName =
                desktopSequenceModeName(state.desktopSequence);
            std::printf("[mdojoxr] desktop sequence: %.*s\n",
                        static_cast<int>(seqName.size()), seqName.data());
        }
        const auto [width, height] = m_hostWindow.framebufferSize();
        DesktopInputState desktopInput = m_config.desktopInputEnabled
            ? readDesktopInput(m_hostWindow.glfw(), width, height, state.desktopPointer)
            : DesktopInputState{};
        // ESC is translated into the same host-close flag as a native window
        // close. Re-check before capture so an operator close request cannot
        // admit one additional canonical/session step.
        if (m_hostWindow.shouldClose()) return false;
        if (state.desktopSequence == DesktopSequenceMode::BasicDemo) {
            if (!state.desktopDemoStartedAt) {
                state.desktopDemoStartedAt = offeredClock.sourceTimeSeconds;
            }
            if (hasDesktopDemoOverride(desktopInput)) {
                result.gfxProfile.workloadChanged();
            }
            desktopInput = mergeDesktopDemoInput(
                desktopInput,
                sampleDesktopBasicDemoSequence(
                    completedBeforeStep,
                    offeredClock.sourceTimeSeconds - *state.desktopDemoStartedAt));
        }
        if (state.desktopSequence == DesktopSequenceMode::Benchmark) {
            desktopInput = sampleDesktopBenchmarkSequence(
                completedBeforeStep, desktopBenchmarkTime(completedBeforeStep));
        }
        if (state.desktopSequence == DesktopSequenceMode::GalleryHover) {
            desktopInput = DesktopInputState{};
            desktopInput.aimEngaged = false;
            desktopInput.galleryHover = true;
        }
        if (state.desktopSequence != DesktopSequenceMode::Off &&
            state.desktopSequence != DesktopSequenceMode::GalleryHover) {
            // Scripted controller motion is intentional input, including its
            // initial rest frames; preserve the existing demo trajectories.
            state.desktopPointer.engaged = true;
            desktopInput.aimEngaged = true;
        }
        m_sessionExecution.setDesktopInput(desktopInput);
    }

    // ── Authoritative session admission & cadence commitment ─────────────
    // `admitHostStep` owns the shared tentative clock sample -> SessionExecution
    // advance -> failure/EOF handling -> accepted-step cadence commitment.
    const std::optional<AdmittedHostStep> admittedStep = admitHostStep(
        m_sessionExecution, state.stepClock, result, offeredClock,
        state.desktopSequence == DesktopSequenceMode::Benchmark
            ? std::optional<double>{desktopBenchmarkTime(completedBeforeStep)}
            : std::nullopt,
        [](const TrackingPipeline::TrackingFailure& failure) {
            const char* detail = TrackingPipeline::captureFailureDetailName(failure);
            std::fprintf(stderr, "[mdojoxr] tracking capture failed: %s%s%s%s\n",
                         TrackingPipeline::captureFailureReasonName(failure.reason),
                         detail != nullptr ? " (" : "",
                         detail != nullptr ? detail : "",
                         detail != nullptr ? ")" : "");
        },
        [this](const TrackingPipeline::TrackingEnd& end) {
            std::printf("[mdojoxr] replay-once completed after %u frames (%s)\n",
                        m_sessionExecution.completedSteps(),
                        TrackingPipeline::captureEndReasonName(end.reason));
        });
    if (!admittedStep.has_value()) {
        return false;
    }

    const RunStepClockSample& stepClockSample = admittedStep->clockSample;
    const SessionExecution::CompletedStep& runStep = admittedStep->completed;
    const TrackingPipeline::TrackingSample& capture = runStep.capture;
    const TrackingTransitionEffects& transitionEffects = runStep.transition;

    state.trackingTransitionNotice.observeTransition(
        transitionEffects.reanchorKinematicHistory);
    state.trackingRecoveryNotice.observeTracking(capture.frame);

    const bool presentationRecovery = state.presentationRecoveryNotice.pending();
    const bool trackingRecovery = state.trackingRecoveryNotice.pending();
    const bool trackingSourceTransition = state.trackingTransitionNotice.pending();

    // Both platform hosts use this exact projection transaction. It owns only
    // temporal presentation history and audio adaptation; durable session truth
    // remains frozen in runStep.
    const SessionPresentationFrame projection =
        prepareDojoFramePresentation(state.sessionPresentation, runStep, m_audio);
    const TrackingFrame& tracking = projection.tracking;
    const CompletedSessionStep& completedStep = projection.completed;
    const SessionReadView& sessionView = projection.session;
    const SessionSnapshot& liveSession = projection.snapshot;
    const double simulationTime = completedStep.sourceElapsedSeconds;
    const ReachFocusHint& reachFocusHint = sessionView.reachFocus;
    const GuidedReachCalibrationState& guidedReachCalibration =
        runStep.guidedReachCalibration;
    state.camera = desktopPlayerView(tracking, projection.feedback, m_config.basicGame);
    // Inspection consumes completed state but never changes its head/listener,
    // recorded tracking, game simulation or presentation clock.
    if (m_config.testDurationSeconds > 0)
        state.camera = desktopInspectionView(state.camera, m_config.testView);

    // ── Exact-step presentation intent ────────────────────────────────────
    if (state.timedTest.selectCapture(result.desktopTimedTest, runStep.completedStepCount,
                                      DesktopTimedTest::Clock::now()) &&
        !result.screenshotEvidence.selectTargetFrame(runStep.completedStepCount)) {
        result.failHost(OperationalFailureStage::SessionExecution,
                        "timed capture target selection failed");
        return false;
    }
    const auto screenshotFrame = result.screenshotEvidence.targetFrame();
    const bool screenshotTargetStep = screenshotFrame > 0 &&
        runStep.completedStepCount == screenshotFrame;
    if (screenshotTargetStep) {
        if (presentationAvailable) {
            (void)requestScreenshotCapture(
                m_presentation->frameLoop(), result.screenshotEvidence,
                static_cast<int>(screenshotFrame), completedBeforeStep,
                m_config.screenshotPath, m_presentation->captureStamp(), static_cast<float>(simulationTime));
        } else {
            result.screenshotEvidence.markTargetFrameSkipped();
        }
    }

    const HudModel& hud = sessionView.hudModel();
    const HostHudBanners hudBanners = m_config.hudEnabled
        ? formatHostHudBanners(m_config.focusPlan, m_config.objective,
                               m_config.termination.sessionSeconds,
                               liveSession, simulationTime)
        : HostHudBanners{};

    if (m_config.basicGame) {
        if (changed(state.lastScore, hud.score)) {
            std::printf("[mdojoxr] score %u (deflections %u)\n",
                        state.lastScore, hud.deflections);
        }
        if (changed(state.lastHitsTaken, hud.hitsTaken)) {
            std::printf("[mdojoxr] ouch! bolts taken: %u\n", state.lastHitsTaken);
        }
        // Bitwise OR is intentional: both change detectors must update their
        // stored values even if the first one reports a change.
        if (changed(state.lastCombo, hud.combo) |
            changed(state.lastBestCombo, hud.bestCombo)) {
            std::printf("[mdojoxr] flow combo %u (best %u)\n",
                        state.lastCombo, state.lastBestCombo);
        }
    }

    // ── Replaceable presentation projection ───────────────────────────────
    DojoHudNoticeAdmission hudNoticeAdmission;
    std::optional<FrameReceipt> frameReceipt;
    if (presentationAvailable) {
        frameReceipt = m_presentation->renderFrame(
            state.camera, static_cast<float>(simulationTime),
            [&](Drawable& draw, const DojoGameplayDrawResources& gameplayDraw) {
                if (screenshotTargetStep)
                    result.screenshotEvidence.bindRoom03B2RenderedTime(
                        runStep.completedStepCount, draw.precisePresentationTimeSeconds(),
                        draw.presentationTimeSeconds());
                applyDojoPresentationSlice(draw, gameplayDraw, projection,
                                           state.sessionPresentation);

                if (m_config.hudEnabled) {
                    const VkExtent2D extent = m_presentation->swapchain().extent();
                    const bool coachingAllowed = movementCoachingAllowed(sessionView);
                    const HudModel presentationHud = movementCoachingHudModel(sessionView);
                    const BasicQuietGuidance quietGuidance =
                        resolveBasicQuietGuidance(sessionView);
                    hudNoticeAdmission = drawDojoHud(draw, DojoHudCompositionInput{
                        .model = presentationHud,
                        .tracking = tracking,
                        .framebufferExtent = {extent.width, extent.height},
                        .trainingFocusTitle = hudBanners.focusBanner,
                        .basicTraining = &sessionView.basicTraining,
                        .achievementBanner = runStep.achievementBannerText(),
                        .sessionProgress = hudBanners.sessionProgress,
                        .sceneAssetStatus = state.sceneAssetBanner,
                        .meshAmbientProbe = ambientProbeName(resolveAmbientProbe(
                            m_config.ambientProbe, state.graphicsQuality.effective())),
                        .trackingSourceTransitions = runStep.trackingSourceTransitions,
                        .reachFocusConfidence = reachFocusHint.confidence,
                        .reachFocus = coachingAllowed ? &reachFocusHint : nullptr,
                        .guidedReachCalibration = guidedReachCalibration,
                        .movementPrompt = movementCoachingPrompt(sessionView),
                        .detail = DojoHudDetail::CompactPreview,
                        .sceneAssetFallback = state.sceneAssetFallback,
                        .reachFocusHintValid = coachingAllowed && reachFocusHint.valid,
                        .recordingFailed = runStep.recordingFailedAfterCapture,
                        .trackingSourceTransition = trackingSourceTransition,
                        .trackingRecovery = trackingRecovery,
                        .presentationRecovery = presentationRecovery,
                        .replayPresentation = m_config.replayRun,
                        .reachExploration = quietGuidance.exploration,
                        .basicFinalCreditHint = quietGuidance.finalCreditHint,
                        .flowProgress = &sessionView.flowProgress,
                        .basicDrill = &sessionView.basicDrill,
                    });
                    drawRoomIdentityHud(draw, m_presentation->roomSourcePath(),
                                        extent.width, extent.height,
                                        m_presentation->roomName());
                }
            });
    }

    const DesktopPresentationStepDisposition presentationDisposition =
        observeDesktopPresentationStep(
            frameReceipt, m_presentation.get(),
            DesktopPresentationStepObservers{
                .presentation = result.presentation,
                .presentationRecoveryNotice = state.presentationRecoveryNotice,
                .trackingRecoveryNotice = state.trackingRecoveryNotice,
                .trackingTransitionNotice = state.trackingTransitionNotice,
                .screenshotEvidence = result.screenshotEvidence,
                .submittedFrameStats = result.submittedFrameStats,
                .submittedFramePhaseStats = result.submittedFramePhaseStats,
                .frameAttemptTimingStats = result.frameAttemptTimingStats,
            },
            screenshotTargetStep, hudNoticeAdmission,
            stepClockSample.hasPreviousAccepted,
            stepClockSample.secondsSincePreviousAccepted);

    (void)result.screenshotEvidence.pollAsyncPublication();

    if (frameReceipt && frameReceipt->presentationConfirmed) {
        state.timedTest.observeConfirmed(result.desktopTimedTest, runStep.completedStepCount,
                                         DesktopTimedTest::Clock::now());
    }

    if (frameReceipt) {
        // Borrow only before any host recovery/replacement below. Last-good
        // graph telemetry must still match this receipt's retired native serial.
        GfxGraphPassSource graphSource{};
        const bool graphEnabled = m_presentation && !m_presentation->retired() &&
            m_presentation->gpuPassTimingEnabled();
        if (graphEnabled) graphSource = {&m_presentation->lastRenderGpuTelemetry(),
            m_presentation->generation().device, m_presentation->gpuTimingRendererId()};
        result.gfxProfile.observe(frameReceipt->timing, frameReceipt->beginGeneration.device,
            graphEnabled ? &graphSource : nullptr);
    } else {
        result.gfxProfile.interrupt();
    }

    // ── Durable termination before presentation mutation ──────────────────
    // Presentation observation above is lifetime-neutral. The exact accepted
    // sample now gets one and only one chance to resolve semantic termination
    // before a surface is replaced, a device island is retired, or a new
    // candidate is constructed. A simultaneous transport fault is still kept
    // in presentation provenance, but it cannot rewrite why the run finished.
    if (const std::optional<SessionTerminationReason> stop =
            resolveRunTermination(m_config.termination, runStep.terminationFacts())) {
        result.terminationReason = *stop;
        reportHostTermination(*stop, m_config.termination,
                              runStep.completedStepCount, &liveSession, false);
        return false;
    }

    // Structural observation failures become host failures only if durable run
    // policy actually needs another step. The already-completed step above is
    // never reinterpreted or retried.
    if (presentationDisposition == DesktopPresentationStepDisposition::InvalidHostState) {
        return routePresentationStepFailure(result,
                                            PresentationStepFailure::InvalidHostState);
    }

    // A deadline never replaces an earlier durable failure. Once that step
    // and its presentation observation are resolved, no extra step is needed.
    if (state.timedTest.durationReached(result.desktopTimedTest, DesktopTimedTest::Clock::now())) {
        result.terminationReason = SessionTerminationReason::WallTimeLimit;
        return false;
    }

    // ── Recovery only for a continuing run ────────────────────────────────
    // First admit the just-observed fault. This is the earliest point where
    // surface/device ownership may change. A device fault may retire the old
    // island and schedule a complete candidate transaction below.
    if (presentationDisposition ==
        DesktopPresentationStepDisposition::HostRecoveryRequired) {
        if (!frameReceipt || !m_presentation) {
            return routePresentationStepFailure(
                result, PresentationStepFailure::MissingRecoveryContext);
        }
        HostPresentationTimingScope recoveryTiming(
            result.frameAttemptTimingStats, HostPresentationOperation::Recovery);
        const DesktopRecoveryResult admitted = beginDesktopPresentationRecovery(
            *frameReceipt, *m_presentation, state.desktopRecovery);
        recoveryTiming.finish();
        if (admitted.progress == DesktopRecoveryProgress::Failed) {
            return routePresentationStepFailure(
                result, PresentationStepFailure::RecoveryAdmissionFailed,
                admitted.detail.c_str(), static_cast<std::int32_t>(admitted.result));
        }
    }

    // Candidate reconstruction is a presentation-side generation transition,
    // not a retry of capture or gameplay. The completed durable step is never
    // executed twice, including across deferred reconstruction attempts.
    if (state.desktopRecovery.pending()) {
        HostPresentationTimingScope recoveryTiming(
            result.frameAttemptTimingStats, HostPresentationOperation::Recovery);
        const DesktopRecoveryResult rebuilt = advanceDesktopPresentationRecovery(
            m_presentation, m_hostWindow, state.desktopRecovery);
        recoveryTiming.finish();
        if (rebuilt.progress == DesktopRecoveryProgress::Failed) {
            return routePresentationStepFailure(
                result, PresentationStepFailure::ReconstructionFailed,
                rebuilt.detail.c_str(), static_cast<std::int32_t>(rebuilt.result));
        }
        if (rebuilt.progress == DesktopRecoveryProgress::DeviceReconstructed) {
            result.sceneAssets = m_presentation->sceneAssetStatus();
            state.refreshSceneAssets(result.sceneAssets);
        }
    }

    // Submitted frames are paced by the selected present mode. Only skipped,
    // suspended, or recovery steps receive bounded host backoff.
    paceDesktopHostStep(hostStepStarted, state.desktopRecovery, frameReceipt);
    return true;
}

}  // namespace mdojo
