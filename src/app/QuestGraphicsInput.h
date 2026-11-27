#pragma once

// Pure host operator intent over an already-admitted tracking sample. The
// caller queues any resulting X/Y request only after the session step is known
// to continue; graphics replacement remains at the next native host boundary.

#include <cstdint>

#include "tracking/TrackingFrame.h"

namespace mdojo {

struct QuestGraphicsIntent {
    bool toggleDetail = false;
    bool toggleProfile = false;
};

class QuestGraphicsInput {
public:
    void reset() noexcept {
        m_primed = false;
        m_previousButtons = 0;
    }

    // continuous is the completed step's tracking/presentation continuity,
    // not frame cadence inferred from the renderer. A held button on return
    // from missing tracking or a new acquisition origin is not a new press.
    [[nodiscard]] QuestGraphicsIntent observe(
        const TrackingFrame& tracking, bool captureLive, bool continuous) noexcept {
        const bool eligible = captureLive &&
            tracking.sourceKind == static_cast<std::uint8_t>(TrackingSourceKind::LiveXR) &&
            tracking.headsetTracked != 0 && tracking.leftControllerTracked != 0;
        if (!eligible) {
            reset();
            return {};
        }

        constexpr std::uint32_t buttonsMask =
            ControllerButton::Primary | ControllerButton::Secondary;
        const std::uint32_t buttons = tracking.leftController.buttons & buttonsMask;
        if (!m_primed || !continuous) {
            m_primed = true;
            m_previousButtons = buttons;
            return {};
        }

        // Rising edges are the bits present now but absent in the previous
        // continuous sample: current & ~previous. Held buttons emit nothing.
        const std::uint32_t pressed = buttons & ~m_previousButtons;
        m_previousButtons = buttons;
        return {
            .toggleDetail = (pressed & ControllerButton::Primary) != 0,
            .toggleProfile = (pressed & ControllerButton::Secondary) != 0,
        };
    }

private:
    std::uint32_t m_previousButtons = 0;
    bool m_primed = false;
};

}  // namespace mdojo
