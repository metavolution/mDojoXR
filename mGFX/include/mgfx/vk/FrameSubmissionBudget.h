// mgfx/vk/FrameSubmissionBudget.h -- bounded per-frame submission policy.
//
// FrameLoop owns queue submission. Producers may contribute external
// synchronization or a completion callback, but neither channel may grow
// during a frame: predictable submission memory is part of frame stability.
#pragma once

#include <cstddef>
#include <cstdint>

namespace mgfx::vk {

// Resource-free declaration of what one adapter intends to append to the
// current queue submission. It is a capacity query only; FrameLoop remains the
// sole owner of the actual semaphore/callback records.
struct FrameSubmissionDemand {
    std::uint32_t externalWaits    = 0;
    std::uint32_t externalSignals  = 0;
    std::uint32_t commitCallbacks  = 0;
};

struct FrameSubmissionBudget {
    std::uint32_t maxExternalSemaphores = 8;
    std::uint32_t maxCommitCallbacks    = 8;

    // `additional` defaults to one record, matching the single-append callers.
    // Overflowed `queued` values (queued > max) are always rejected.
    [[nodiscard]] constexpr bool acceptsExternal(
        std::size_t queued, std::size_t additional = 1U) const noexcept {
        return queued <= maxExternalSemaphores
            && additional <= maxExternalSemaphores - queued;
    }

    [[nodiscard]] constexpr bool acceptsCommit(
        std::size_t queued, std::size_t additional = 1U) const noexcept {
        return queued <= maxCommitCallbacks
            && additional <= maxCommitCallbacks - queued;
    }
};

}  // namespace mgfx::vk
