#pragma once

#include <cstdint>
#include "mgfx/TemporalMotionContract.h"

namespace mgfx {

// Construction-owned observation layouts. Disabled preserves legacy TAA.
enum class TemporalDepthHistoryMode : std::uint8_t {
    Disabled,
    PackedMotion,
    SeparateExpectedDepth,
};

[[nodiscard]] constexpr bool validTemporalDepthHistoryMode(TemporalDepthHistoryMode mode) noexcept {
    return mode == TemporalDepthHistoryMode::Disabled ||
           mode == TemporalDepthHistoryMode::PackedMotion ||
           mode == TemporalDepthHistoryMode::SeparateExpectedDepth;
}

[[nodiscard]] constexpr bool temporalDepthHistoryEnabled(TemporalDepthHistoryMode mode) noexcept {
    return mode != TemporalDepthHistoryMode::Disabled;
}

[[nodiscard]] constexpr bool separateTemporalExpectedDepth(TemporalDepthHistoryMode mode) noexcept {
    return mode == TemporalDepthHistoryMode::SeparateExpectedDepth;
}

// The selected layouts require optional shader artifacts and their producers.
[[nodiscard]] constexpr bool temporalDepthHistoryBuilt() noexcept {
#if defined(MGFX_ENABLE_DEPTH_TAA) && MGFX_ENABLE_DEPTH_TAA
    return true;
#else
    return false;
#endif
}

inline constexpr float kTemporalDepthTolerance = MGFX_TEMPORAL_DEPTH_TOLERANCE;
inline constexpr float kTemporalInvalidExpectedDepth = MGFX_TEMPORAL_INVALID_EXPECTED_DEPTH;

} // namespace mgfx
