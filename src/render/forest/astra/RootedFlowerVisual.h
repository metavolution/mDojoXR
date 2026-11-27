#pragma once

#include <cmath>
#include "render/forest/ForestNoiseField.h"

namespace mdojo::forest::astra {

struct FlowerVisual {
    mgfx::math::vec3 tint{1.0f};
    float emission = 0.0f;
};

// Absolute presentation time makes pause, seek, stereo replay and recovery
// independent of frame rate. No position integration: the root is immutable.
inline FlowerVisual evaluateFlowerVisual(std::uint32_t seed, float time) noexcept {
    const float t = std::isfinite(time) ? time : 0.0f;
    const float phase = hash01(seed) * 6.2831853f;
    const float wave = 0.5f + 0.5f * std::sin(0.28f * t + phase);
    const float hue = hash01(seed ^ 0x91a3u) + 0.035f * std::sin(t * 0.12f + phase);
    return {glm::mix(mgfx::math::vec3(0.55f), evalFlowerSpectralColor(hue, 0.35f), 0.72f),
            0.10f + 0.28f * wave * wave};
}

} // namespace mdojo::forest::astra
