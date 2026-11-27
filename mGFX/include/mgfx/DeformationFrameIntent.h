#pragma once

#include "mgfx/math/Types.h"

#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>

namespace mgfx {

// Presentation-only values for one frame family. Applications may select a
// paused/replayed phase without changing any scientific clock or scheduling.
// Empty fields inherit renderer time/weather; explicit zero remains an override.
struct DeformationFrameIntent {
    std::optional<float> phaseSeconds;
    std::optional<math::vec3> windVelocity; // World units per second.
    // 0 selects steady sway; 1 preserves the existing travelling-gust model.
    std::optional<float> gustStrength;
    // Nonzero pilot continuity epoch; host increments on camera/scene cuts.
    std::uint64_t temporalViewEpoch = 0;

    [[nodiscard]] bool valid() const noexcept {
        return (!phaseSeconds || std::isfinite(*phaseSeconds))
            && (!windVelocity || finite(*windVelocity))
            && (!gustStrength || (std::isfinite(*gustStrength) && *gustStrength >= 0.0f && *gustStrength <= 1.0f));
    }

    // The result directly fills existing ViewBlock::windParams (xyz wind, w phase).
    // Check selected values as well as requests: finite weather factors can still
    // overflow when multiplied, while a valid explicit override needs no fallback.
    [[nodiscard]] math::vec4 resolve(const math::vec3& defaultWind,
                                     float defaultPhaseSeconds) const {
        const auto wind = windVelocity.value_or(defaultWind);
        const float phase = phaseSeconds.value_or(defaultPhaseSeconds);
        if (!finite(wind) || !std::isfinite(phase)) {
            throw std::invalid_argument("deformation frame requires finite wind and phase");
        }
        return math::vec4(wind, phase);
    }

private:
    [[nodiscard]] static bool finite(const math::vec3& value) noexcept {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }
};

} // namespace mgfx
