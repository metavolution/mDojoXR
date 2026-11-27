// mgfx/vk/FrameTiming.h -- copied CPU evidence from one renderer attempt.
#pragma once

#include "mgfx/vk/FrameOutcome.h"
#include "mgfx/vk/FrameGpuTiming.h"
#include "mgfx/vk/RecordedViewOrigins.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <limits>

namespace mgfx::vk {

using FrameCpuClock = std::chrono::steady_clock;

[[nodiscard]] inline std::int64_t frameCpuTimeNs() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        FrameCpuClock::now().time_since_epoch()).count();
}

[[nodiscard]] inline bool frameTimingDiagnosticsEnabled() noexcept {
    static const bool enabled = std::getenv("MGFX_FRAME_TIMING") != nullptr ||
                                std::getenv("MGFX_FRAME_TRACE") != nullptr;
    return enabled;
}

// RecordCallback contains Engine's phases; GraphRecord is CPU command recording.
// These inclusive parents must not be added to their children to estimate cost.
enum class FrameCpuPhase : std::uint8_t {
    PresentationAdmission,
    RendererPreparation,
    FenceWait,
    CaptureCompletion,
    TransportAcquire,
    AcquireRecovery,
    CommandBegin,
    RecordCallback,
    ViewsAndSnapshots,
    DrawCollection,
    DrawClassification,
    ScenePreparation,
    GraphDeclaration,
    XrViewAcquireWait,
    GraphCompile,
    GraphRecord,
    SubmitHandoff,
    SubmitPreparation,
    QueueSubmit,
    SubmitCommit,
    PresentRetirement,
    TransportPresent,
    PresentRecovery,
    Cleanup,
    Count,
};

inline constexpr std::size_t kFrameCpuPhaseCount =
    static_cast<std::size_t>(FrameCpuPhase::Count);

[[nodiscard]] inline constexpr const char* frameCpuPhaseName(FrameCpuPhase phase) noexcept {
    switch (phase) {
        case FrameCpuPhase::PresentationAdmission: return "presentation-admission";
        case FrameCpuPhase::RendererPreparation: return "renderer-preparation";
        case FrameCpuPhase::FenceWait: return "slot-fence-wait";
        case FrameCpuPhase::CaptureCompletion: return "capture-completion";
        case FrameCpuPhase::TransportAcquire: return "transport-acquire";
        case FrameCpuPhase::AcquireRecovery: return "acquire-recovery";
        case FrameCpuPhase::CommandBegin: return "command-begin";
        case FrameCpuPhase::RecordCallback: return "record-callback-inclusive";
        case FrameCpuPhase::ViewsAndSnapshots: return "views-and-snapshots";
        case FrameCpuPhase::DrawCollection: return "draw-collection";
        case FrameCpuPhase::DrawClassification: return "draw-classification";
        case FrameCpuPhase::ScenePreparation: return "scene-preparation";
        case FrameCpuPhase::GraphDeclaration: return "graph-declaration";
        case FrameCpuPhase::XrViewAcquireWait: return "xr-eye-acquire-wait";
        case FrameCpuPhase::GraphCompile: return "graph-compile";
        case FrameCpuPhase::GraphRecord: return "graph-record-cpu-inclusive";
        case FrameCpuPhase::SubmitHandoff: return "submit-ownership-handoff";
        case FrameCpuPhase::SubmitPreparation: return "submit-preparation";
        case FrameCpuPhase::QueueSubmit: return "queue-submit-call";
        case FrameCpuPhase::SubmitCommit: return "submit-ownership-commits";
        case FrameCpuPhase::PresentRetirement: return "present-retirement";
        case FrameCpuPhase::TransportPresent: return "transport-present-end";
        case FrameCpuPhase::PresentRecovery: return "post-present-recovery";
        case FrameCpuPhase::Cleanup: return "frame-cleanup";
        case FrameCpuPhase::Count: return "unknown";
    }
    return "unknown";
}

struct FramePhaseTiming {
    double seconds = 0.0;
    std::uint32_t entered = 0;
    std::uint32_t completed = 0;

    // Completion describes scope exit, not success of a native call. A returned
    // VkResult failure still has a complete duration and a separate disposition.
    [[nodiscard]] bool complete() const noexcept {
        return entered != 0 && entered == completed;
    }
};

// FrameLoop owns this value through preparation, cadence and native cleanup.
// Diagnostic clocks are opt-in; attempt/submission/outcome facts are always fresh.
// No field claims current-frame GPU completion or physical display confirmation.
struct FrameTimingSample {
    bool sampled = false;
    bool submitted = false;
    // Resolved during this sampled attempt only; not evidence of submission or
    // displayed views. Unresolved, unsampled and skipped attempts remain unknown.
    RecordedViewOrigins viewOrigins{};
    // Only populated when this attempt's timestamped queue submission is accepted.
    // retiredGpu below belongs to an earlier submission and must never supply it.
    std::uint64_t acceptedGpuSubmission = 0;
    // Coarse projections retained for existing summaries. Acquire excludes
    // capture/recovery; submit and present aggregate their named child phases.
    double fenceWaitSeconds = 0.0;
    double acquireSeconds = 0.0;
    double prepareSeconds = 0.0;
    double recordSeconds = 0.0;
    double submitSeconds = 0.0;
    double presentSeconds = 0.0;

    bool attempted = false;
    bool commandsRecorded = false;  // successful vkEndCommandBuffer
    bool outcomeKnown = false;     // false on exception; do not read outcome
    bool interrupted = false;
    FrameOutcome outcome = FrameOutcome::SkippedZeroExtent;
    double attemptSeconds = 0.0;   // includes cleanup; excludes prior host work
    std::array<FramePhaseTiming, kFrameCpuPhaseCount> phases{};

    // Separate delayed observation: this belongs to a PREVIOUS submission,
    // even when the current attempt skips, fails, or has CPU clocks disabled.
    GpuTimingStatus gpuTimingStatus = GpuTimingStatus::Disabled;
    GpuTimingSample retiredGpu{};

    [[nodiscard]] const FramePhaseTiming& phase(FrameCpuPhase phase) const noexcept {
        return phases[static_cast<std::size_t>(phase)];
    }
};

// A synchronous, non-owning measurement. nullptr disables every diagnostic
// clock/exception read. Fixed counters aggregate repeated stereo visits without
// per-eye event storage; unwind retains elapsed time without marking completion.
class FramePhaseScope {
public:
    explicit FramePhaseScope(FramePhaseTiming* observation) noexcept
        : m_observation(observation) {
        if (!m_observation) return;
        m_exceptions = std::uncaught_exceptions();
        m_start = FrameCpuClock::now();
        increment(m_observation->entered);
    }

    FramePhaseScope(FrameTimingSample* sample, FrameCpuPhase phase) noexcept
        : FramePhaseScope(sample && sample->sampled
              ? &sample->phases[static_cast<std::size_t>(phase)] : nullptr) {}

    ~FramePhaseScope() noexcept { finish(); }
    FramePhaseScope(const FramePhaseScope&) = delete;
    FramePhaseScope& operator=(const FramePhaseScope&) = delete;

    void finish() noexcept {
        if (!m_observation) return;
        m_observation->seconds +=
            std::chrono::duration<double>(FrameCpuClock::now() - m_start).count();
        if (std::uncaught_exceptions() == m_exceptions) {
            increment(m_observation->completed);
        }
        m_observation = nullptr;
    }

private:
    static void increment(std::uint32_t& value) noexcept {
        if (value != std::numeric_limits<std::uint32_t>::max()) ++value;
    }

    FramePhaseTiming* m_observation = nullptr;
    FrameCpuClock::time_point m_start{};
    int m_exceptions = 0;
};

}  // namespace mgfx::vk
