#pragma once

#include <cstddef>
#include <expected>
#include <span>

#include "ReplayWindow.h"

namespace streaming_showcase {

struct ReplayPublicationPlan {
    mgfx::scene::SceneReplayCost total{};
    std::size_t dropCount = 0;
};

// Resolve application admission before installing a handle or deactivating an
// older chunk. This value owns no resources and reserves no renderer capacity.
// A rolling window supplies only active costs, in oldest-publication order.
[[nodiscard]] inline std::expected<ReplayPublicationPlan, const char*>
planReplayPublication(const mgfx::scene::SceneReplayCost& used,
                      const mgfx::scene::SceneReplayCost& candidate,
                      const mgfx::scene::SceneReplayCost& limits,
                      std::span<const mgfx::scene::SceneReplayCost> activeOldestFirst,
                      std::size_t windowCapacity,
                      std::size_t nearestCapacity) noexcept {
    if (windowCapacity != 0 && nearestCapacity != 0)
        return std::unexpected("nearest replay and rolling window are mutually exclusive");

    if (nearestCapacity != 0) {
        // A resident must fit alone. Camera selection computes the frame total
        // after installation; residency itself does not add to current replay.
        const auto admitted = tryAdmitReplayCost({}, candidate, limits);
        if (!admitted)
            return std::unexpected(replayAdmissionFailureMessage(admitted.error()));
        return ReplayPublicationPlan{used, 0};
    }

    if (windowCapacity != 0) {
        const auto window = planReplayWindow(activeOldestFirst, candidate, limits, windowCapacity);
        if (!window)
            return std::unexpected(replayWindowFailureMessage(window.error()));
        return ReplayPublicationPlan{window->total, window->dropCount};
    }

    const auto admitted = tryAdmitReplayCost(used, candidate, limits);
    if (!admitted)
        return std::unexpected(replayAdmissionFailureMessage(admitted.error()));
    return ReplayPublicationPlan{*admitted, 0};
}

} // namespace streaming_showcase
