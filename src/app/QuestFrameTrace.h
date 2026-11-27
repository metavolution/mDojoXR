#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <memory>

#include "app/GfxProfileSeries.h"
#include "mgfx/vk/XRFrameReceipt.h"

namespace mdojo {

struct QuestTraceClockAnchor {
    std::int64_t monotonicBeforeNs = 0, realtimeUnixNs = 0, monotonicAfterNs = 0;
};

inline QuestTraceClockAnchor questTraceClockAnchor() noexcept {
    const auto before = mgfx::vk::frameCpuTimeNs();
    const auto wall = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return {before, wall, mgfx::vk::frameCpuTimeNs()};
}

struct QuestTraceProfileState {
    GfxProfileStatus status = GfxProfileStatus::Disabled;
    std::uint32_t window = 0, warmed = 0, measured = 0;
};

inline QuestTraceProfileState questTraceProfileState(
    const GfxProfileWindow& primary, const GfxProfileSeries& series) noexcept {
    const auto index = series.enabled()
        ? std::min(series.completed(), series.target() - 1) : 0u;
    const auto& window = series.enabled() ? series.window(index) : primary;
    return {window.status(), index, window.warmed(), window.measured()};
}

struct QuestFrameTraceRow {
    std::uint64_t attempt = 0, device = 0, completedStep = 0, acceptedSubmission = 0;
    std::uint64_t retiredSubmission = 0;
    std::int64_t start = 0, sessionBegin = 0, sessionEnd = 0;
    std::int64_t renderBegin = 0, renderEnd = 0, captureRequest = 0, end = 0;
    QuestTraceProfileState before{}, after{};
    mgfx::vk::XRFrameReceipt xr{};
    bool xrObserved = false, rendererObserved = false, submitted = false;
    bool rendererOutcomeKnown = false, unwound = false;
    mgfx::vk::FrameOutcome rendererOutcome{};
    mgfx::vk::RecordedViewOrigins viewOrigins{};
    double retiredGpuSeconds = 0;
    bool retiredGpuAvailable = false;
    std::array<mgfx::vk::FramePhaseTiming, mgfx::vk::kFrameCpuPhaseCount> cpuPhases{};
};

// One allocation before the loop; no overwrite, strings, IO or heap growth in
// frame scopes. 16384 rows exceed 135 seconds at90Hz. Faster suspended polling
// can exhaust storage; explicit overflow makes that trace incomplete.
class QuestFrameTrace {
public:
    static constexpr std::size_t kCapacity = 16384;
    explicit QuestFrameTrace(std::size_t capacity = kCapacity)
        : m_capacity(std::min(capacity, kCapacity)),
          m_rows(std::make_unique<QuestFrameTraceRow[]>(m_capacity)),
          m_start(questTraceClockAnchor()) {}

    QuestFrameTraceRow* begin() noexcept {
        ++m_observed;
        if (m_count == m_capacity) { ++m_dropped; return nullptr; }
        auto& row = m_rows[m_count++];
        row.attempt = m_observed;
        row.start = mgfx::vk::frameCpuTimeNs();
        return &row;
    }
    void finish() noexcept {
        if (!m_finished) { m_end = questTraceClockAnchor(); m_finished = true; }
    }
    std::size_t size() const noexcept { return m_count; }
    std::size_t capacity() const noexcept { return m_capacity; }
    std::uint64_t dropped() const noexcept { return m_dropped; }
    bool finished() const noexcept { return m_finished; }
    const QuestFrameTraceRow& row(std::size_t i) const noexcept { return m_rows[i]; }
    const QuestTraceClockAnchor& startAnchor() const noexcept { return m_start; }
    const QuestTraceClockAnchor& endAnchor() const noexcept { return m_end; }
private:
    std::size_t m_capacity = 0, m_count = 0;
    std::unique_ptr<QuestFrameTraceRow[]> m_rows;
    QuestTraceClockAnchor m_start{}, m_end{};
    std::uint64_t m_observed = 0, m_dropped = 0;
    bool m_finished = false;
};

class QuestFrameTraceScope {
public:
    QuestFrameTraceScope(QuestFrameTrace* trace, const GfxProfileWindow& profile,
                        const GfxProfileSeries& series) noexcept
        : m_row(trace ? trace->begin() : nullptr), m_profile(profile), m_series(series) {
        if (m_row) {
            m_exceptions = std::uncaught_exceptions();
            m_row->before = questTraceProfileState(profile, series);
        }
    }
    ~QuestFrameTraceScope() noexcept {
        if (!m_row) return;
        m_row->after = questTraceProfileState(m_profile, m_series);
        m_row->unwound = std::uncaught_exceptions() != m_exceptions;
        m_row->end = mgfx::vk::frameCpuTimeNs();
    }
    QuestFrameTraceScope(const QuestFrameTraceScope&) = delete;
    QuestFrameTraceScope& operator=(const QuestFrameTraceScope&) = delete;
    QuestFrameTraceRow* row() noexcept { return m_row; }
    static void mark(std::int64_t& value) noexcept { value = mgfx::vk::frameCpuTimeNs(); }
    void observeXR(const mgfx::vk::XRFrameReceipt& receipt) noexcept {
        if (m_row) { m_row->xr = receipt; m_row->xrObserved = true; }
    }
    void observeRenderer(const mgfx::vk::FrameTimingSample& timing) noexcept {
        if (!m_row) return;
        m_row->rendererObserved = true;
        // A second observation must never retain origins from the first.
        m_row->viewOrigins = {};
        if (timing.sampled && timing.submitted && timing.commandsRecorded)
            m_row->viewOrigins = timing.viewOrigins;
        m_row->submitted = timing.submitted;
        m_row->acceptedSubmission = timing.acceptedGpuSubmission;
        m_row->rendererOutcomeKnown = timing.outcomeKnown;
        m_row->rendererOutcome = timing.outcome;
        m_row->cpuPhases = timing.phases;
        // Retirement describes this observation, not an earlier call on the
        // same host attempt (for example before a recovery/retry boundary).
        m_row->retiredSubmission = 0;
        m_row->retiredGpuAvailable = false;
        m_row->retiredGpuSeconds = 0;
        if (timing.retiredGpu.retired) {
            m_row->retiredSubmission = timing.retiredGpu.identity.submission;
            m_row->retiredGpuAvailable = timing.retiredGpu.available;
            m_row->retiredGpuSeconds = timing.retiredGpu.seconds;
        }
    }
private:
    QuestFrameTraceRow* m_row;
    const GfxProfileWindow& m_profile;
    const GfxProfileSeries& m_series;
    int m_exceptions = 0;
};

} // namespace mdojo
