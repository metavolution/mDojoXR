#pragma once

// Host-loop policy only: Engine reports presentation facts; this standalone
// showcase decides whether it can continue. It does not reconstruct native
// owners or introduce session/gameplay authority.
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>

#include "mgfx/vk/FrameOutcome.h"

namespace mgfx::proc2b_showcase {

enum class ShowcaseFrameAction : std::uint8_t { Continue, Complete, Failed };

class ShowcaseFrameProgress {
public:
    explicit ShowcaseFrameProgress(int frameLimit) {
        if (frameLimit < 0) throw std::invalid_argument("showcase frame limit must be nonnegative");
        m_limit = static_cast<std::uint64_t>(frameLimit);
    }

    [[nodiscard]] ShowcaseFrameAction observe(vk::FrameOutcome outcome) noexcept {
        // A terminal decision is sticky; repeated host calls cannot erase the
        // first failure or consume more budget after completion.
        if (m_failure) return ShowcaseFrameAction::Failed;
        if (m_limit != 0 && m_attempts >= m_limit) return ShowcaseFrameAction::Complete;
        if (m_attempts != std::numeric_limits<std::uint64_t>::max()) ++m_attempts;

        switch (outcome) {
            case vk::FrameOutcome::SkippedZeroExtent:
            case vk::FrameOutcome::SkippedSwapchainRecreated:
            case vk::FrameOutcome::SkippedImageUnavailable:
            case vk::FrameOutcome::SkippedPresentationUnavailable:
            case vk::FrameOutcome::SubmittedPresented:
            case vk::FrameOutcome::SubmittedSwapchainRecreated:
            case vk::FrameOutcome::SubmittedSwapchainRecreationDeferred:
            case vk::FrameOutcome::SubmittedPresentationSkipped:
                break;
            case vk::FrameOutcome::SkippedRenderTargetRebuildFailed:
            case vk::FrameOutcome::SurfaceReplacementRequired:
            case vk::FrameOutcome::DeviceReconstructionRequired:
            default:
                // This small demo has no presentation-island recovery owner.
                // Stop instead of reusing an unusable native generation or
                // claiming success. Unknown future outcomes fail closed.
                m_failure = outcome;
                return ShowcaseFrameAction::Failed;
        }
        // Preserve --max-frames as an attempt budget, not proof of visible
        // presentation. Minimized/acquire-timeout runs must still be bounded.
        return m_limit != 0 && m_attempts >= m_limit
            ? ShowcaseFrameAction::Complete : ShowcaseFrameAction::Continue;
    }

    [[nodiscard]] std::uint64_t attempts() const noexcept { return m_attempts; }
    [[nodiscard]] std::optional<vk::FrameOutcome> failure() const noexcept { return m_failure; }

    [[nodiscard]] const char* failureDiagnostic() const noexcept {
        if (!m_failure) return "no showcase presentation failure";
        switch (*m_failure) {
            case vk::FrameOutcome::SkippedRenderTargetRebuildFailed:
                return "showcase render-target rebuild failed";
            case vk::FrameOutcome::SurfaceReplacementRequired:
                return "showcase native surface requires replacement";
            case vk::FrameOutcome::DeviceReconstructionRequired:
                return "showcase logical device requires reconstruction";
            default:
                return "showcase received an unrecognized frame outcome";
        }
    }

private:
    std::uint64_t m_limit = 0;
    std::uint64_t m_attempts = 0;
    std::optional<vk::FrameOutcome> m_failure;
};

} // namespace mgfx::proc2b_showcase
