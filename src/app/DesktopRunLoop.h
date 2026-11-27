#pragma once

// Active desktop-session execution phase.
//
// DojoApp remains the composition root: it chooses policies and constructs the
// durable session-execution/presentation owners. DesktopRunLoop owns only the
// *ordering* and transient state of an already-prepared run. That split keeps
// the critical transaction readable without creating a generic scheduler:
//
//   host events -> monotonic step-time sample -> canonical capture
//               -> continuity -> one domain step
//               -> shared transient projection -> desktop render
//               -> termination -> recovery -> pacing
//
// The runner never owns canonical tracking, gameplay, recording, or Vulkan
// resources. Durable capture/continuity/domain ordering is delegated to the
// presentation-neutral SessionExecution seam. It borrows tracking/session
// owners synchronously. `RunStepClock` and `SessionPresentationState` keep the
// host-neutral timing/projection transaction identical to Quest without owning
// native host or renderer lifetime. The loop returns copied run facts for
// finalization only after pending readback and the final live presentation island
// have crossed explicit retirement boundaries. Teardown failure is evidence, not
// session authority.

#include <memory>
#include <string>

#include "app/AmbientProbe.h"
#include "app/DesktopInspectionView.h"
#include "app/RunObjective.h"
#include "app/RunTermination.h"
#include "app/SessionRunResult.h"
#include "tracking/DesktopDemoSequence.h"
#include "training/FocusPlan.h"

namespace mgfx::vk { class Window; }

namespace mdojo {

class DesktopPresentationRuntime;
class SessionExecution;

namespace audio { class AudioEngine; }

// Immutable app-owned policy borrowed for one active run. References are used
// intentionally: these values were already resolved by DojoApp and must not be
// reinterpreted by the loop.
struct DesktopRunLoopConfig {
    RunTerminationPolicy termination{};
    const RunObjective& objective;
    const FocusPlan& focusPlan;
    const std::string& screenshotPath;
    int screenshotFrame = 0;
    int testDurationSeconds = 0;
    int testCaptureAfterSeconds = 0;
    DesktopInspectionView testView = DesktopInspectionView::Front;
    int resizeSmokeFrame = 0;
    AmbientProbe ambientProbe = AmbientProbe::Stable;
    bool basicGame = false;
    DesktopSequenceMode desktopSequence = DesktopSequenceMode::Off;
    bool hudEnabled = false;
    bool replayRun = false;
    GfxProfileMode gfxProfile = GfxProfileMode::Off;
    std::string gfxProfileReportPath;
    bool desktopInputEnabled = true;
};

class DesktopRunLoop {
public:
    DesktopRunLoop(DesktopRunLoopConfig config,
                   mgfx::vk::Window& hostWindow,
                   std::unique_ptr<DesktopPresentationRuntime>& presentation,
                   SessionExecution& sessionExecution,
                   audio::AudioEngine& audio);

    // Execute until a typed terminal condition is reached. Runtime exceptions
    // are converted to HostFailure so already-recorded/session evidence can be
    // finalized by DojoApp. Presentation capture retirement, explicit island
    // retirement, and audio shutdown happen before the copied result is returned.
    [[nodiscard]] SessionRunResult execute();

private:
    struct LoopState;

    // Returns true when another host step may run. A false result always leaves
    // the terminal reason in `result` and never advances the accepted sample a
    // second time.
    [[nodiscard]] bool executeOneStep(LoopState& state, SessionRunResult& result);

    DesktopRunLoopConfig m_config;
    mgfx::vk::Window& m_hostWindow;
    std::unique_ptr<DesktopPresentationRuntime>& m_presentation;
    SessionExecution& m_sessionExecution;
    audio::AudioEngine& m_audio;
};

}  // namespace mdojo
