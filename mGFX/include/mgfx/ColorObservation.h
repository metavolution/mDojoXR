#pragma once

#include <mgfx/pbr/RenderSchema.h>

#include <cmath>
#include <cstdint>

namespace mgfx {

// Artistic observation of authored mesh RGB, before material/texture and lighting.
// These styles do not interpret scientific channels or encode a display target.
// Numeric IDs and payload tags must match mesh_color_observation.glsl.
enum class ColorObservationStyle : std::uint32_t {
    Source = 0U,
    Subtractive = 1U,
    Diverging = 2U,
    Luminous = 3U,
};

struct ColorObservation final {
    ColorObservationStyle style = ColorObservationStyle::Source;
    float exposure = 1.0f;
    float gamma = 1.0f;

    [[nodiscard]] bool valid() const noexcept {
        return static_cast<std::uint32_t>(style) <= 3U
            && std::isfinite(exposure) && exposure >= 0.0f && exposure <= 64.0f
            && std::isfinite(gamma) && gamma >= 0.0625f && gamma <= 16.0f;
    }

    // Bit 12 is shared with ArcLengthPulse. The negative w tag disambiguates
    // this payload from the pulse's nonnegative emissive multiplier lane.
    // Do not combine with kinetic, emissive-scale, path-travel, inspection or
    // world-wetness payloads; those features also own these push-constant lanes.
    [[nodiscard]] static constexpr std::uint32_t featureFlags() noexcept {
        return pbr::kFeatureFlagColorObservation;
    }

    [[nodiscard]] math::vec4 extraData() const noexcept {
        return {exposure, gamma, static_cast<float>(style), -1.0f};
    }

    [[nodiscard]] static bool validPayload(const math::vec4& payload) noexcept {
        // Check exact float IDs before integer conversion (including NaN/inf).
        const bool styleValid = payload.z == 0.0f || payload.z == 1.0f
            || payload.z == 2.0f || payload.z == 3.0f;
        if (!styleValid || payload.w != -1.0f) return false;
        return ColorObservation{static_cast<ColorObservationStyle>(
            static_cast<std::uint32_t>(payload.z)), payload.x, payload.y}.valid();
    }
};

// Optional graphical ocean detail uses the selected geometry publication's
// presentation time, not a live producer clock. Wind and spatial units remain
// application-owned. This is an artistic shading observation, not solver state.
// A separate tag preserves all three color lanes without growing the mesh ABI.
struct OceanColorObservation final {
    ColorObservation color{};
    float presentationTime = 0.0f;

    [[nodiscard]] bool valid() const noexcept {
        return color.valid() && std::isfinite(presentationTime)
            && presentationTime >= 0.0f
            && std::isfinite(-2.0f - presentationTime);
    }

    [[nodiscard]] static constexpr std::uint32_t featureFlags() noexcept {
        return ColorObservation::featureFlags() | pbr::kFeatureFlagOceanMicroNormal;
    }

    [[nodiscard]] math::vec4 extraData() const noexcept {
        auto payload = color.extraData();
        payload.w = -2.0f - presentationTime;
        return payload;
    }

    [[nodiscard]] static bool validPayload(math::vec4 payload) noexcept {
        if (!std::isfinite(payload.w) || payload.w > -2.0f) return false;
        payload.w = -1.0f;
        return ColorObservation::validPayload(payload);
    }
};

} // namespace mgfx
