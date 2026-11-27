#pragma once

// Showcase-only camera schedule. Readback callbacks report completion; only the
// host's next frame boundary advances the camera, never a callback mid-frame.
#include <array>
#include <cstdint>
#include <stdexcept>

#include "InspectionViewControl.h"
#include "mgfx/vk/FrameOutcome.h"

namespace mgfx::proc2b_showcase {

class InspectionTour {
public:
    enum class Phase { Settling, Readback, Captured, Complete, Failed, RetryPending };
    static constexpr std::array views{
        InspectionViewControl::View::Front, InspectionViewControl::View::Garden,
        InspectionViewControl::View::Ceiling, InspectionViewControl::View::Floor};

    explicit InspectionTour(unsigned settleFrames = 12, bool frontOnly = false)
        : m_required(settleFrames), m_stopCount(frontOnly ? 1u : static_cast<unsigned>(views.size())) {
        if (settleFrames == 0 || settleFrames > 120)
            throw std::invalid_argument("tour settle frames must be in [1,120]");
    }
    [[nodiscard]] Phase phase() const noexcept { return m_phase; }
    [[nodiscard]] unsigned stop() const noexcept { return m_stop; }
    [[nodiscard]] bool ready() const noexcept {
        return m_phase == Phase::Settling && m_settled == m_required;
    }
    [[nodiscard]] InspectionViewControl view() const noexcept {
        return InspectionViewControl(views[m_stop < views.size() ? m_stop : views.size() - 1]);
    }
    void observe(vk::FrameOutcome outcome) noexcept {
        if (m_phase != Phase::Settling) return;
        // Stability is a consecutive run, not a lifetime count across resizes
        // or suspended presentation. Keep the count bounded after admission.
        if (!vk::frameOutcomePresentationConfirmed(outcome)) m_settled = 0;
        else if (m_settled < m_required) ++m_settled;
    }
    [[nodiscard]] bool beginCapture() noexcept {
        if (!ready()) return false;
        m_phase = Phase::Readback;
        return true;
    }
    void captureCompleted(bool success) noexcept {
        if (m_phase == Phase::Readback)
            m_phase = success ? Phase::Captured : Phase::Failed;
    }
    void captureDiscarded() noexcept {
        if (m_phase == Phase::Readback) m_phase = Phase::RetryPending;
    }
    void fail() noexcept { m_phase = Phase::Failed; }
    void advance() noexcept {
        if (m_phase != Phase::Captured && m_phase != Phase::RetryPending) return;
        // A discarded readback retries this camera only at the host boundary.
        if (m_phase == Phase::Captured) ++m_stop;
        m_settled = 0;
        m_phase = m_stop == m_stopCount ? Phase::Complete : Phase::Settling;
    }

private:
    unsigned m_required;
    unsigned m_stopCount;
    unsigned m_settled = 0;
    unsigned m_stop = 0;
    Phase m_phase = Phase::Settling;
};

} // namespace mgfx::proc2b_showcase
