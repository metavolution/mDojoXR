#pragma once

#include <cstdint>

namespace mdojo {

// Finite authoring choices, selected once by the product generation. These
// bound real geometry; lowering alpha alone would retain fragment coverage.
enum class Room01sGlowShape : std::uint8_t { Reference, Compact };

struct Room01sGlowShapeParams {
    float targetRadiusScale;
    float targetProximityScale;
    float targetMotionScale;
    float targetWorldRadius;
    float targetTangent;
    float saberWorldRadius;
    float saberTangent;
};

[[nodiscard]] constexpr Room01sGlowShapeParams room01sGlowShapeParams(
        Room01sGlowShape shape) noexcept {
    if (shape == Room01sGlowShape::Compact)
        return {1.25f, 0.15f, 0.08f, 0.35f, 0.22f, 0.030f, 0.12f};
    return {1.45f, 0.25f, 0.12f, 0.50f, 0.30f, 0.045f, 0.16f};
}

} // namespace mdojo
