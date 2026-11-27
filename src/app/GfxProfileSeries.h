#pragma once

#include "app/GfxProfile.h"

namespace mdojo {

// Bounded same-process evidence. Windows never reset source/gameplay time.
class GfxProfileSeries {
public:
    static constexpr std::uint32_t kMaxWindows = 40;
    void configure(std::uint32_t count) noexcept {
        *this = GfxProfileSeries{};
        if (count == 1) return; // Existing short protocol remains the primary window.
        m_target = count;
        if (count != 2 && count != 5 && count != kMaxWindows) { fail("invalid-window-count"); return; }
        m_windows[0].configure(GfxProfileMode::Room01);
    }
    void observe(const mgfx::vk::FrameTimingSample& timing, std::uint64_t device) noexcept {
        if (!enabled() || terminal()) return;
        const auto& sample = timing.retiredGpu;
        if ((timing.attempted && !timing.submitted) || timing.interrupted || (timing.outcomeKnown &&
            mgfx::vk::frameOutcomeRequiresHostRecovery(timing.outcome))) { interrupt(); return; }
        if (sample.retired && sample.identity.submission != 0) {
            const auto& id = sample.identity;
            if (m_last != 0) {
                const auto& first = m_windows[0].identity();
                if (device != m_windows[0].device() || id.workload != first.workload ||
                    id.presentation != first.presentation || id.width != first.width ||
                    id.height != first.height) { fail("workload-changed"); return; }
                if (id.submission <= m_last) return;
                if (id.submission != m_last + 1) { fail("submission-gap"); return; }
                // Includes the boundary between windows: never silently wait
                // past an empty submission once continuous evidence starts.
                if (!sample.renderCoverage.complete(id.workload.views)) {
                    fail("incomplete-render-views"); return;
                }
            }
            if (timing.attempted && sample.renderCoverage.complete(id.workload.views))
                m_last = id.submission;
        }
        auto& current = m_windows[m_completed];
        current.observe(timing, device);
        if (!current.terminal()) return;
        if (!current.completeWithAvailableSamples()) { fail("window-incomplete-or-unavailable"); return; }
        ++m_completed;
        if (m_completed < m_target) m_windows[m_completed].configure(GfxProfileMode::Room01);
    }
    void interrupt() noexcept { if (enabled() && !terminal() && m_last != 0) fail("presentation-interrupted"); }
    void finish() noexcept {
        if (enabled() && !terminal()) { m_windows[m_completed].finish(); fail("run-ended-before-series"); }
    }
    [[nodiscard]] bool enabled() const noexcept { return m_target != 0; }
    [[nodiscard]] bool complete() const noexcept { return enabled() && !m_failed && m_completed == m_target; }
    [[nodiscard]] bool terminal() const noexcept { return m_failed || complete(); }
    [[nodiscard]] const char* reason() const noexcept { return complete() ? "series-complete" : m_reason; }
    [[nodiscard]] std::uint32_t target() const noexcept { return m_target; }
    [[nodiscard]] std::uint32_t completed() const noexcept { return m_completed; }
    [[nodiscard]] const GfxProfileWindow& window(std::uint32_t i) const { return m_windows.at(i); }
private:
    void fail(const char* reason) noexcept { m_failed = true; m_reason = reason; }
    const char* m_reason = "waiting-for-series";
    std::array<GfxProfileWindow, kMaxWindows> m_windows{};
    std::uint64_t m_last = 0;
    std::uint32_t m_target = 0, m_completed = 0;
    bool m_failed = false;
};

[[nodiscard]] inline constexpr int questProfileSteps(std::uint32_t windows) noexcept {
    return windows == 1 ? 1200 : static_cast<int>(windows * 1080 + 120);
}

} // namespace mdojo
