#pragma once

// Transient UI state for a recovered presentation-target rebuild. This stays
// separate from PresentationOutcomeSummary: the summary is durable evidence,
// while this value decides whether one subsequent HUD frame should notify the
// operator. Neither form of presentation state may alter session truth.

#include "app/SubmittedPresentationNotice.h"

namespace mdojo {

class PresentationRecoveryNotice {
public:
    [[nodiscard]] bool pending() const noexcept { return m_notice.pending(); }

    // A failed rebuild cannot render a HUD. Keep the notice pending through
    // unrelated skipped frames, and consume it only after the caller confirms
    // a HUD-capable submitted frame rendered the recovery banner.
    void observe(mgfx::vk::FrameOutcome outcome, bool recoveryNoticeRendered) noexcept {
        if (outcome == mgfx::vk::FrameOutcome::SkippedRenderTargetRebuildFailed) {
            m_notice.raise();
        } else {
            m_notice.observePresentation(outcome, recoveryNoticeRendered);
        }
    }

private:
    SubmittedPresentationNotice m_notice;
};

}  // namespace mdojo
