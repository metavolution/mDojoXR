#pragma once

// Transient presentation state for recovery of the headset/saber tracking
// pair. It observes canonical frames without changing them and is consumed
// only after a submitted HUD frame displays the notice. Rules, recording,
// analytics, and persistence remain independent of this UI feedback.

#include "app/SubmittedPresentationNotice.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

class TrackingRecoveryNotice {
public:
    [[nodiscard]] bool pending() const noexcept { return m_notice.pending(); }

    void observeTracking(const TrackingFrame& frame) noexcept {
        const bool criticalPairTracked = frame.headsetTracked != 0 &&
                                         frame.rightControllerTracked != 0;
        if (!criticalPairTracked) {
            // A new loss supersedes an unshown recovery claim: the HUD must
            // never say "restored" while the current canonical frame is lost.
            m_notice.clear();
            m_criticalLossObserved = true;
        } else if (m_criticalLossObserved) {
            m_criticalLossObserved = false;
            m_notice.raise();
        }
    }

    void observePresentation(mgfx::vk::FrameOutcome outcome,
                             bool recoveryNoticeRendered) noexcept {
        m_notice.observePresentation(outcome, recoveryNoticeRendered);
    }

private:
    bool m_criticalLossObserved = false;
    SubmittedPresentationNotice m_notice;
};

}  // namespace mdojo
