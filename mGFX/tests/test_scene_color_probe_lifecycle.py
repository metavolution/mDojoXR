"""Exercise the production probe settlement methods with host-only owners."""
from pathlib import Path
import os
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

root = Path(__file__).resolve().parents[2]
source = (root / "mGFX/src/Engine_SceneColorProbe.cpp").read_text()
work = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else root / ".work/scene-color-probe"
if not work.is_relative_to(root):
    raise ValueError("fixture directory must remain inside the project")
work.mkdir(parents=True, exist_ok=True)


def method(signature, text=source):
    return block(text, signature)


methods = "\n".join(method(sig) for sig in (
    "bool Engine::requestSceneColorProbe()",
    "bool Engine::cancelSceneColorProbe()",
    "void Engine::finishSceneColorProbe(",
    "void Engine::collectSceneColorProbe(",
    "std::optional<SceneColorProbeResult> Engine::takeSceneColorProbeResult()",
    "void Engine::settleSceneColorProbeAttempt(",
))
methods += "\n" + method("void Engine::waitIdle()", (root / "mGFX/src/Engine.cpp").read_text())
program = r'''
#include "mgfx/SceneColorProbe.h"
#include <vulkan/vulkan_core.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>
using namespace mgfx;
namespace mgfx::vk {
struct FrameLoop {
    enum class PresentationFaultKind { None, SurfaceLost, DeviceLost };
    struct Fault { PresentationFaultKind kind = PresentationFaultKind::None; } fault;
    bool active = false, terminal = false, retired = false;
    std::uint64_t submitted = 0, completed = 0;
    VkResult waitResult = VK_SUCCESS;
    bool frameActive() const noexcept { return active; }
    bool terminalFailure() const noexcept { return terminal; }
    bool retirementStarted() const noexcept { return retired; }
    bool captureShutdownStarted() const noexcept { return retired; }
    const Fault& presentationFault() const noexcept { return fault; }
    std::uint64_t lastSubmittedSerial() const noexcept { return submitted; }
    std::uint64_t completedSubmissionSerial() const noexcept { return completed; }
    VkResult waitIdleChecked() const noexcept { return waitResult; }
};
struct Buffer {
    std::array<std::uint16_t,36> data{};
    int* reads = nullptr;
    void* mapped() noexcept { if (reads) ++*reads; return data.data(); }
};
}
struct Engine {
    enum class SceneProbePhase { Idle, Queued, Prepared, Recorded, Submitted };
    struct PendingSceneColorProbe { SceneProbePhase phase = SceneProbePhase::Idle;
        SceneColorProbeResult result{}; std::shared_ptr<vk::Buffer> buffer; } m_sceneColorProbe;
    std::optional<SceneColorProbeResult> m_sceneColorProbeResult;
    vk::FrameLoop loop; vk::FrameLoop* m_loop = &loop;
    struct PresentationPlan {
        bool direct = false;
        bool directForward() const noexcept { return direct; }
    } m_presentationPathPlan;
    struct Leases {
        std::vector<std::shared_ptr<void>> owners;
        std::uint64_t bytes = 0, submissionSerial = 0;
    };
    std::vector<Leases> m_frameImageLeases, m_framePayloadLeases;
    unsigned cleanupCalls = 0;
    std::uint64_t cleanupSerial = 0;
    // Only observe waitIdle's handoff here; the separate integration fixture
    // executes the real shared collector and retirement algorithms.
    void collectCompletedFrameResources(std::uint64_t serial) {
        ++cleanupCalls; cleanupSerial = serial;
    }
    void waitIdle();
    bool requestSceneColorProbe() noexcept;
    bool cancelSceneColorProbe() noexcept;
    void finishSceneColorProbe(SceneColorProbeStatus) noexcept;
    void collectSceneColorProbe(std::uint64_t) noexcept;
    std::optional<SceneColorProbeResult> takeSceneColorProbeResult() noexcept;
    void settleSceneColorProbeAttempt(std::uint64_t) noexcept;
};
''' + methods + r'''
int main() {
    Engine e;
    assert(!e.cancelSceneColorProbe());
    e.m_presentationPathPlan.direct = true;
    assert(e.requestSceneColorProbe());
    assert(!e.requestSceneColorProbe() && !e.cancelSceneColorProbe());
    auto direct = e.takeSceneColorProbeResult();
    assert(direct && direct->status == SceneColorProbeStatus::Unsupported);
    assert(!e.takeSceneColorProbeResult());
    e.m_presentationPathPlan.direct = false;
    assert(e.requestSceneColorProbe());
    e.loop.active = true;
    assert(!e.cancelSceneColorProbe() && !e.takeSceneColorProbeResult());
    e.loop.active = false;
    assert(e.cancelSceneColorProbe());
    assert(!e.cancelSceneColorProbe() && !e.requestSceneColorProbe());
    auto cancelled = e.takeSceneColorProbeResult();
    assert(cancelled && cancelled->status == SceneColorProbeStatus::Cancelled);
    assert(!e.takeSceneColorProbeResult());
    assert(e.requestSceneColorProbe());
    assert(!e.requestSceneColorProbe() && !e.takeSceneColorProbeResult());
    e.settleSceneColorProbeAttempt(0); // skipped queued frame remains queued
    assert(!e.takeSceneColorProbeResult());
    e.m_sceneColorProbe.result.targetGeneration = 7;
    e.m_sceneColorProbe.result.view.eye.x = 42.0f;
    int reads = 0;
    auto buffer = std::make_shared<vk::Buffer>(); buffer->reads = &reads; buffer->data[0] = 0x3c00;
    auto frameLease = buffer;
    e.m_sceneColorProbe.buffer = buffer;
    e.m_sceneColorProbe.phase = Engine::SceneProbePhase::Recorded;
    e.loop.submitted = 10;
    e.settleSceneColorProbeAttempt(9);
    assert(!e.takeSceneColorProbeResult() && reads == 0);
    e.loop.completed = 9;
    assert(!e.takeSceneColorProbeResult() && reads == 0);
    e.loop.completed = 10;
    auto result = e.takeSceneColorProbeResult();
    assert(result && result->status == SceneColorProbeStatus::Completed && result->submissionSerial == 10);
    assert(result->targetGeneration == 7 && result->view.eye.x == 42.0f && result->rgba16f[0] == 0x3c00);
    assert(reads > 0 && !e.takeSceneColorProbeResult());
    // Cancelling a submitted read must not map its buffer or release the frame's
    // payload owner while native work may still be in flight.
    assert(e.requestSceneColorProbe());
    auto pendingBuffer = std::make_shared<vk::Buffer>();
    std::weak_ptr<vk::Buffer> pendingWeak = pendingBuffer;
    pendingBuffer->reads = &reads;
    e.m_framePayloadLeases.push_back({{pendingBuffer}, 72, 11});
    e.m_sceneColorProbe.buffer = pendingBuffer;
    pendingBuffer.reset();
    e.m_sceneColorProbe.phase = Engine::SceneProbePhase::Submitted;
    e.m_sceneColorProbe.result.submissionSerial = 11;
    reads = 0;
    assert(e.cancelSceneColorProbe());
    result = e.takeSceneColorProbeResult();
    assert(result && result->status == SceneColorProbeStatus::Cancelled && result->submissionSerial == 11);
    assert(reads == 0 && !pendingWeak.expired());
    e.m_framePayloadLeases.clear(); // stand-in for proven completion retirement
    assert(pendingWeak.expired());
    assert(e.requestSceneColorProbe());
    e.m_sceneColorProbe.buffer = buffer;
    e.m_sceneColorProbe.phase = Engine::SceneProbePhase::Prepared;
    e.settleSceneColorProbeAttempt(10);
    result = e.takeSceneColorProbeResult();
    assert(result && result->status == SceneColorProbeStatus::Rejected && result->submissionSerial == 0);
    assert(e.requestSceneColorProbe());
    e.m_sceneColorProbe.buffer = buffer;
    e.m_sceneColorProbe.phase = Engine::SceneProbePhase::Recorded;
    e.settleSceneColorProbeAttempt(10); // recorded but not submitted
    result = e.takeSceneColorProbeResult();
    assert(result && result->status == SceneColorProbeStatus::Rejected);
    assert(e.requestSceneColorProbe());
    e.m_sceneColorProbe.buffer = buffer;
    e.m_sceneColorProbe.phase = Engine::SceneProbePhase::Recorded;
    e.loop.submitted = 11;
    e.loop.fault.kind = vk::FrameLoop::PresentationFaultKind::DeviceLost;
    reads = 0;
    e.settleSceneColorProbeAttempt(10);
    result = e.takeSceneColorProbeResult();
    assert(result && result->status == SceneColorProbeStatus::Rejected && result->submissionSerial == 11);
    assert(reads == 0 && frameLease && !e.requestSceneColorProbe());
    e.loop.fault.kind = vk::FrameLoop::PresentationFaultKind::None;
    e.loop.terminal = true;
    assert(!e.requestSceneColorProbe());
    e.loop.terminal = false;
    e.loop.retired = true;
    assert(!e.requestSceneColorProbe());
    e.loop.retired = false;
    assert(e.requestSceneColorProbe());
    e.loop.terminal = true;
    e.settleSceneColorProbeAttempt(11);
    result = e.takeSceneColorProbeResult();
    assert(result && result->status == SceneColorProbeStatus::Rejected);
    e.loop.terminal = false;
    assert(e.requestSceneColorProbe());
    e.loop.retired = true;
    result = e.takeSceneColorProbeResult();
    assert(result && result->status == SceneColorProbeStatus::Rejected);
    // A successful device wait proves the submitted serial even if frame-slot
    // polling has not advanced its completed serial; a failed wait never maps.
    e.loop.retired = false;
    assert(e.requestSceneColorProbe());
    e.m_sceneColorProbe.buffer = buffer;
    e.m_sceneColorProbe.phase = Engine::SceneProbePhase::Submitted;
    e.m_sceneColorProbe.result.submissionSerial = 11;
    e.loop.completed = 9; reads = 0;
    auto held = std::make_shared<int>(1);
    e.m_frameImageLeases.push_back({{held}, 13, 0});
    e.m_framePayloadLeases.push_back({{held}, 17, 11});
    e.waitIdle();
    result = e.takeSceneColorProbeResult();
    assert(result && result->status == SceneColorProbeStatus::Completed && reads > 0);
    assert(e.cleanupCalls == 1 && e.cleanupSerial == 11 && e.loop.completed == 9);
    assert(e.m_frameImageLeases[0].owners.empty() && e.m_frameImageLeases[0].bytes == 0 &&
           e.m_frameImageLeases[0].submissionSerial == 0);
    assert(e.m_framePayloadLeases[0].owners.empty() && e.m_framePayloadLeases[0].bytes == 0 &&
           e.m_framePayloadLeases[0].submissionSerial == 0);
    assert(e.requestSceneColorProbe());
    e.m_sceneColorProbe.buffer = buffer;
    e.m_sceneColorProbe.phase = Engine::SceneProbePhase::Submitted;
    e.m_sceneColorProbe.result.submissionSerial = 11;
    e.loop.waitResult = VK_ERROR_DEVICE_LOST; reads = 0;
    e.m_frameImageLeases[0] = {{held}, 13, 0};
    e.m_framePayloadLeases[0] = {{held}, 17, 11};
    bool threw = false;
    try { e.waitIdle(); } catch (const std::runtime_error&) { threw = true; }
    result = e.takeSceneColorProbeResult();
    assert(threw && result && result->status == SceneColorProbeStatus::Rejected && reads == 0);
    assert(e.cleanupCalls == 1 && e.cleanupSerial == 11);
    assert(e.m_frameImageLeases[0].owners.size() == 1 && e.m_frameImageLeases[0].bytes == 13 &&
           e.m_frameImageLeases[0].submissionSerial == 0);
    assert(e.m_framePayloadLeases[0].owners.size() == 1 && e.m_framePayloadLeases[0].bytes == 17 &&
           e.m_framePayloadLeases[0].submissionSerial == 11);
    e.loop.active = true;
    bool refusedActive = false;
    try { e.waitIdle(); } catch (const std::logic_error&) { refusedActive = true; }
    assert(refusedActive && e.cleanupCalls == 1 && e.m_framePayloadLeases[0].owners.size() == 1);
    std::puts("Scene color probe lifecycle: checks passed");
}
'''
cpp = work / "scene_color_probe_lifecycle.cpp"
cpp.write_text(program)
binary = work / "scene_color_probe_lifecycle"
glm_include = os.environ.get("MGFX_TEST_GLM_INCLUDE", str(root / "build/mgfx-launcher/_deps/glm-src"))
glm_args = [part for path in glm_include.split(";") if path for part in ("-isystem", path)]
env = dict(os.environ, TMPDIR=str(work))
subprocess.run(["c++", "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror", "-pedantic",
                "-I", str(root / "mGFX/include"), *glm_args, str(cpp), "-o", str(binary)],
               cwd=root, env=env, check=True, timeout=30)
subprocess.run([str(binary)], cwd=root, env=env, check=True, timeout=5)
