#pragma once

#include <cmath>

namespace mdojo {

// Presentation-only minimum for a segment that can form a live blade model.
// Trail history uses the same boundary so it cannot outlive a rejected pose.
inline constexpr float kMinSaberVisualLengthSquared = 1.0e-12f;

[[nodiscard]] inline bool usableSaberVisualLengthSquared(float lengthSquared) noexcept {
    return std::isfinite(lengthSquared) && lengthSquared > kMinSaberVisualLengthSquared;
}

} // namespace mdojo
