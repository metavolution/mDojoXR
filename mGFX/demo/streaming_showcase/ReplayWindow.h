#pragma once

#include <charconv>
#include <cstddef>
#include <expected>
#include <span>
#include <string_view>
#include <system_error>

#include "ReplayAdmission.h"

namespace streaming_showcase {

struct ReplayWindowPlan {
    std::size_t dropCount = 0;
    mgfx::scene::SceneReplayCost total{};
};

enum class ReplayWindowFailure {
    InvalidCapacity,
    InvalidActiveCost,
    QueueItems,
    DynamicInstanceBytes,
};

[[nodiscard]] inline std::expected<std::size_t, ReplayWindowFailure>
parseReplayWindowCapacity(std::string_view text) noexcept {
    if (text.empty()) return std::unexpected(ReplayWindowFailure::InvalidCapacity);
    std::size_t value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value, 10);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || value == 0)
        return std::unexpected(ReplayWindowFailure::InvalidCapacity);
    return value;
}

[[nodiscard]] constexpr const char* replayWindowFailureMessage(ReplayWindowFailure failure) noexcept {
    switch (failure) {
    case ReplayWindowFailure::InvalidCapacity:
        return "replay window capacity must be positive";
    case ReplayWindowFailure::InvalidActiveCost:
        return "active replay costs exceed their limits";
    case ReplayWindowFailure::QueueItems:
        return "per-frame replay item budget exceeded";
    case ReplayWindowFailure::DynamicInstanceBytes:
        return "per-frame replay instance-byte budget exceeded";
    }
    return "invalid replay window failure";
}

// This plan is a CPU value, not an owner change or a queue reservation. The
// caller publishes it only after the candidate handle has been installed.
[[nodiscard]] inline std::expected<ReplayWindowPlan, ReplayWindowFailure>
planReplayWindow(std::span<const mgfx::scene::SceneReplayCost> activeOldestFirst,
                 const mgfx::scene::SceneReplayCost& candidate,
                 const mgfx::scene::SceneReplayCost& limits,
                 std::size_t maxActiveChunks) noexcept {
    if (maxActiveChunks == 0) return std::unexpected(ReplayWindowFailure::InvalidCapacity);

    mgfx::scene::SceneReplayCost retained{};
    for (const auto& cost : activeOldestFirst) {
        const auto total = tryAdmitReplayCost(retained, cost, limits);
        if (!total) return std::unexpected(ReplayWindowFailure::InvalidActiveCost);
        retained = *total;
    }

    const auto alone = tryAdmitReplayCost({}, candidate, limits);
    if (!alone) {
        return std::unexpected(alone.error() == ReplayAdmissionFailure::QueueItems
            ? ReplayWindowFailure::QueueItems : ReplayWindowFailure::DynamicInstanceBytes);
    }

    std::size_t dropCount = 0;
    for (;;) {
        const auto total = tryAdmitReplayCost(retained, candidate, limits);
        // Comparing remaining count avoids overflow when the limit is SIZE_MAX.
        if (activeOldestFirst.size() - dropCount < maxActiveChunks && total)
            return ReplayWindowPlan{dropCount, *total};
        const auto& oldest = activeOldestFirst[dropCount++];
        retained.queueItems -= oldest.queueItems;
        retained.dynamicInstanceBytes -= oldest.dynamicInstanceBytes;
    }
}

} // namespace streaming_showcase
