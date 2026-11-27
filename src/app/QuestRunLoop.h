#pragma once

// Active standalone-XR execution phase.
//
// The ordering mirrors the desktop host's durable contract without importing
// desktop WSI, GLFW, desktop HUD, or recovery machinery. The backend-neutral
// AudioEngine seam is intentionally shared by both hosts:
//
//   Android events -> pending whole-island recovery
//                  -> service queued presentation-quality request
//                  -> OpenXR frame prepare -> canonical capture
//                  -> one SessionRuntime step
//                  -> shared transient audio/history projection
//                  -> live-only haptic + Quest HUD/compositor projection
//                  -> explicit XR frame close + retained native failure receipt
//                  -> normal termination -> admit bounded whole-island recovery
//                  -> stop a continuing run on unhandled XR frame failure
//                  -> queue continuity-safe live operator intent if continuing
//                  -> explicit terminal presentation retirement receipt
//
// QuestPresentationRuntime owns the replaceable GPU/XrSession island.
// SessionExecution remains the only durable tracking->gameplay transaction.
// `RunStepClock` and `SessionPresentationState` are the same small host-neutral
// timing/projection seams used by desktop; they own no OpenXR lifetime. Post-run
// teardown can fail process status, but it cannot rewrite the already-resolved
// session termination reason.

#include <memory>

#include "app/RunObjective.h"
#include "app/RunTermination.h"
#include "app/SessionRunResult.h"

namespace mdojo {

namespace audio { class AudioEngine; }

class QuestHostLifecycle;
class QuestPresentationRecovery;
class QuestPresentationRuntime;
class SessionExecution;

struct QuestRunLoopConfig {
    RunTerminationPolicy termination{};
    RunObjective objective{};
    bool automatedTest = false;
    std::uint32_t profileWindows = 1;
    std::uint32_t runSeconds = 0; // Monotonic wall-time cap, independent of source time.
    std::uint32_t captureAfterSeconds = 0; // Timed live capture, measured from first projection.
    std::string automationRunToken;
    int screenshotFrame = 0;
    std::string screenshotPath;
    GfxProfileMode gfxProfile = GfxProfileMode::Off;
    std::string gfxProfileReportPath;
    bool frameTrace = false;
    bool liveFrameTrace = false;
    std::string frameTracePath;
    std::string liveTimingReportPath;
};

class QuestRunLoop {
public:
    QuestRunLoop(QuestRunLoopConfig config,
                 QuestHostLifecycle& host,
                 std::unique_ptr<QuestPresentationRuntime>& presentation,
                 QuestPresentationRecovery& presentationRecovery,
                 SessionExecution& sessionExecution,
                 audio::AudioEngine& audio);

    [[nodiscard]] SessionRunResult execute();

private:
    struct LoopState;
    [[nodiscard]] bool executeOneStep(LoopState& state, SessionRunResult& result);

    QuestRunLoopConfig m_config;
    QuestHostLifecycle& m_host;
    std::unique_ptr<QuestPresentationRuntime>& m_presentation;
    QuestPresentationRecovery& m_presentationRecovery;
    SessionExecution& m_sessionExecution;
    audio::AudioEngine& m_audio;
};

}  // namespace mdojo
