#pragma once

#include <cmath>

namespace mgfx {

// Match the finite-or-zero and [0,1] weather packing used by the view UBO.
// Call with the frozen frame input, not a later collection-time setter value.
[[nodiscard]] inline bool postDepthDemand(bool configuredDepth,
                                          float rainIntensity,
                                          float snowIntensity) noexcept {
    const auto active = [](float value) noexcept {
        return std::isfinite(value) && value > 0.0f;
    };
    return configuredDepth || active(rainIntensity) || active(snowIntensity);
}

} // namespace mgfx
