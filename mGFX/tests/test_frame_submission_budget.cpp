#include <mgfx/vk/FrameSubmissionBudget.h>

int main() {
    using mgfx::vk::FrameSubmissionBudget;

    constexpr FrameSubmissionBudget budget{
        .maxExternalSemaphores = 8U,
        .maxCommitCallbacks = 4U,
    };

    static_assert(budget.acceptsExternal(0U, 8U));
    static_assert(!budget.acceptsExternal(1U, 8U));
    static_assert(budget.acceptsExternal(7U, 1U));
    static_assert(!budget.acceptsExternal(8U, 1U));
    static_assert(budget.acceptsCommit(2U, 2U));
    static_assert(!budget.acceptsCommit(3U, 2U));

    // Oversized queued counts can occur only through corrupted state, but the
    // arithmetic must remain safe rather than underflowing max - queued.
    static_assert(!budget.acceptsExternal(9U, 0U));
    static_assert(!budget.acceptsCommit(5U, 0U));
    return 0;
}
