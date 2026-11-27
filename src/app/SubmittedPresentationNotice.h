#pragma once

// A one-shot operator cue may be cleared only after a submitted HUD frame has
// actually rendered it. Domain-specific notice classes own when to raise or
// cancel this state; this helper owns the common presentation-delivery rule.

#include "mgfx/vk/FrameOutcome.h"

namespace mdojo {

class SubmittedPresentationNotice {
public:
    [[nodiscard]] bool pending() const noexcept { return m_pending; }

    void raise() noexcept { m_pending = true; }
    void clear() noexcept { m_pending = false; }

    void observePresentation(mgfx::vk::FrameOutcome outcome,
                             bool noticeRendered) noexcept {
        if (m_pending && noticeRendered && mgfx::vk::frameOutcomeSubmitted(outcome)) {
            m_pending = false;
        }
    }

private:
    bool m_pending = false;
};

}  // namespace mdojo
