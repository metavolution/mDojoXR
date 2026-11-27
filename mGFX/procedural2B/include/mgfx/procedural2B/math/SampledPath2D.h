#pragma once

#include <cstdint>
#include <vector>
#include "mgfx/procedural2B/math/PatternDomain2D.h"

namespace mgfx::procedural2B::math2B {

struct PathSample2D {
    math::vec2 position{0.0f};
    float halfWidth = 0.0f;
    float arcLength = 0.0f;
};

// Ordered centerline samples, with widths in the same local units. No graph
// junctions are implied by crossings. Closed paths omit a duplicate last point.
struct SampledPath2D {
    PatternDomain2D domain;
    std::uint64_t id = 0;
    bool closed = false;
    std::vector<PathSample2D> samples;
};

} // namespace mgfx::procedural2B::math2B
