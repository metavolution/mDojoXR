#pragma once

#include <cstdint>

namespace mdojo {

// Playback health is separate from verified recording identity and clean EOF.
// These are host-clock limits, not permission to rewrite or replace evidence.
enum class ReplayPlaybackFailure : std::uint8_t {
    None,
    TimelineUnrepresentable,
    LoopDurationUnrepresentable,
    ClockOverflow,
    ClockPrecisionExhausted,
    LoopLimitReached,
};

[[nodiscard]] constexpr const char* replayPlaybackFailureName(
    ReplayPlaybackFailure failure) noexcept {
    switch (failure) {
        case ReplayPlaybackFailure::None: return "none";
        case ReplayPlaybackFailure::TimelineUnrepresentable: return "timeline-unrepresentable";
        case ReplayPlaybackFailure::LoopDurationUnrepresentable: return "loop-duration-unrepresentable";
        case ReplayPlaybackFailure::ClockOverflow: return "clock-overflow";
        case ReplayPlaybackFailure::ClockPrecisionExhausted: return "clock-precision-exhausted";
        case ReplayPlaybackFailure::LoopLimitReached: return "loop-limit-reached";
    }
    return "unknown-replay-playback-failure";
}

}  // namespace mdojo
