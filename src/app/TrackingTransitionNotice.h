#pragma once

// One submitted HUD frame may explain a canonical source handoff to the
// operator. This is presentation-only: source choice, TrackingFrame bytes,
// movement rules, recorder state, and review provenance remain elsewhere.

#include "app/SubmittedPresentationNotice.h"

namespace mdojo {

class TrackingTransitionNotice {
public:
    [[nodiscard]] bool pending() const noexcept { return m_notice.pending(); }

    // A new source segment already caused its domain/presentation history
    // effects. This notice only makes that established fact visible.
    void observeTransition(bool beganNewSourceSegment) noexcept {
        if (beganNewSourceSegment) m_notice.raise();
    }

    // Keep the cue through skipped frames; consume it only after the app
    // confirms it was included in a submitted HUD frame.
    void observePresentation(mgfx::vk::FrameOutcome outcome,
                             bool noticeRendered) noexcept {
        m_notice.observePresentation(outcome, noticeRendered);
    }

private:
    SubmittedPresentationNotice m_notice;
};

}  // namespace mdojo
