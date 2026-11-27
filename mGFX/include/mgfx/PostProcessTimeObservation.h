#pragma once

#include <algorithm>
#include <cmath>

namespace mgfx {

// A fact about the packed view's weather, not another clock or settings owner.
// Standalone callers may omit it: unknown observations preserve animated time.
struct PostProcessTimeObservation {
    bool known = false;
    bool animated = false;
};

[[nodiscard]] inline PostProcessTimeObservation observePostProcessWeatherTime(
        float rain, float snow, float cloudCoverage) noexcept {
    if (!std::isfinite(rain) || !std::isfinite(snow) || !std::isfinite(cloudCoverage))
        return {};
    // Match post.frag's precipitation and postfx_background.glsl's cloud gate.
    // FXAA can inspect uncovered neighbors, so camera/center depth is no proof.
    return {true, rain > 0.0f || snow > 0.0f ||
                  std::clamp(cloudCoverage, 0.0f, 1.0f) > 0.01f};
}

[[nodiscard]] constexpr bool requiresPostProcessTime(
        bool selectedEffectsNeedTime, PostProcessTimeObservation weather) noexcept {
    return selectedEffectsNeedTime || !weather.known || weather.animated;
}

} // namespace mgfx
