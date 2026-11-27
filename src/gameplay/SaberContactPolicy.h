#pragma once

// Product contact geometry in meters. Presentation consumes the same core/glow
// dimensions; catch forgiveness is a separate, explicit gameplay policy.
#include <cstdint>

namespace mdojo {

struct SaberGeometry {
    static constexpr float kEmitterOffsetFromGrip = 0.28f;
    static constexpr float kBladeLength = 0.80f;
    static constexpr float kCoreRadius = 0.012f;
    static constexpr float kGlowRadius = 0.018f;
    static constexpr float kContactMarginBeyondGlow = 0.002f;
};

enum class SaberContactMode : uint8_t { MinimalForgiveness, BladeOnly };

inline constexpr float saberContactRadius(SaberContactMode mode) noexcept {
    return mode == SaberContactMode::BladeOnly ? SaberGeometry::kCoreRadius
        : SaberGeometry::kGlowRadius + SaberGeometry::kContactMarginBeyondGlow;
}

inline constexpr const char* saberContactModeName(SaberContactMode mode) noexcept {
    return mode == SaberContactMode::BladeOnly ? "blade-only" : "minimal";
}

}  // namespace mdojo
