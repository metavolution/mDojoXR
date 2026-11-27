#pragma once

#include <cmath>
#include "mgfx/math/Types.h"

namespace mgfx::procedural2B::math2B {

// Coordinates are pattern-local units, not a world-space distance certificate.
// The first stroke consumer is bounded; periodic fields need a separate contract.
struct PatternDomain2D {
    math::vec2 min{-1.0f};
    math::vec2 max{1.0f};

    [[nodiscard]] bool valid() const noexcept {
        const auto span = max - min;
        return std::isfinite(min.x) && std::isfinite(min.y) &&
            std::isfinite(max.x) && std::isfinite(max.y) &&
            std::isfinite(span.x) && std::isfinite(span.y) &&
            span.x > 0.0f && span.y > 0.0f;
    }
    [[nodiscard]] math::vec2 fromUv(math::vec2 uv) const noexcept {
        return min + uv * (max - min);
    }
};

} // namespace mgfx::procedural2B::math2B
