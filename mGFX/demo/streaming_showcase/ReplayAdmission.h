#pragma once

#include <expected>

#include "mgfx/scene/SceneReplayCost.h"

namespace streaming_showcase {

enum class ReplayAdmissionFailure { QueueItems, DynamicInstanceBytes };

// Application policy for replaying every admitted chunk once per frame. The
// result is a candidate aggregate, not a queue reservation. Publish it only
// after the corresponding immutable scene handle has been installed.
// Byte limits describe payload from an aligned arena offset, not native VRAM.
[[nodiscard]] inline std::expected<mgfx::scene::SceneReplayCost, ReplayAdmissionFailure>
tryAdmitReplayCost(const mgfx::scene::SceneReplayCost& used,
                   const mgfx::scene::SceneReplayCost& candidate,
                   const mgfx::scene::SceneReplayCost& limits) noexcept {
    if (used.queueItems > limits.queueItems ||
        candidate.queueItems > limits.queueItems - used.queueItems)
        return std::unexpected(ReplayAdmissionFailure::QueueItems);
    if (used.dynamicInstanceBytes > limits.dynamicInstanceBytes ||
        candidate.dynamicInstanceBytes > limits.dynamicInstanceBytes - used.dynamicInstanceBytes)
        return std::unexpected(ReplayAdmissionFailure::DynamicInstanceBytes);
    return mgfx::scene::SceneReplayCost{
        used.queueItems + candidate.queueItems,
        used.dynamicInstanceBytes + candidate.dynamicInstanceBytes};
}

[[nodiscard]] constexpr const char* replayAdmissionFailureMessage(
    ReplayAdmissionFailure failure) noexcept {
    switch (failure) {
    case ReplayAdmissionFailure::QueueItems:
        return "per-frame replay item budget exceeded";
    case ReplayAdmissionFailure::DynamicInstanceBytes:
        return "per-frame replay instance-byte budget exceeded";
    }
    return "invalid replay admission failure";
}

} // namespace streaming_showcase
