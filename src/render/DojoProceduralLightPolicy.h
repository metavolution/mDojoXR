#pragma once

#include <cmath>
#include <cstddef>
#include <span>

#include "render/DojoVisualProfile.h"

namespace mdojo {

// Keep selected slot indices and shadow ownership while omitting renderer work
// for known local lights whose finite color × radiance is exactly zero.
[[nodiscard]] inline mgfx::pbr::LightDescriptor proceduralAccentForRenderer(
    const mgfx::pbr::LightDescriptor& source) {
    auto result = source;
    const bool local = result.kind == mgfx::pbr::LightKind::Point ||
                       result.kind == mgfx::pbr::LightKind::Spot ||
                       result.kind == mgfx::pbr::LightKind::AreaRect ||
                       result.kind == mgfx::pbr::LightKind::AreaDisk;
    const bool finiteOutput = std::isfinite(result.radiance) &&
                              std::isfinite(result.color.x) &&
                              std::isfinite(result.color.y) &&
                              std::isfinite(result.color.z);
    const bool zeroColor = result.color.x == 0.0f && result.color.y == 0.0f &&
                           result.color.z == 0.0f;
    if (local && !result.castsShadow && finiteOutput &&
        (result.radiance == 0.0f || zeroColor)) {
        result.kind = mgfx::pbr::LightKind::None;
    }
    return result;
}

// Apply the existing procedural rig policy to a not-yet-published profile.
// Inactive accents still occupy their selected positions: filtering must not
// promote later lights or change directional and shadow indices.
inline void applyProceduralLightPolicy(
    DojoVisualProfile& profile, std::span<const mgfx::pbr::LightDescriptor> lights) {
    constexpr std::size_t kMaxAccentLights = 14;
    std::size_t firstAccent = 0;
    if (lights.size() >= 2 &&
        lights[0].kind == mgfx::pbr::LightKind::Directional &&
        lights[1].kind == mgfx::pbr::LightKind::Directional) {
        profile.lights[0] = lights[0];
        profile.lights[1] = lights[1];
        firstAccent = 2;
    }
    for (std::size_t i = firstAccent;
         i < lights.size() && profile.accentLights.size() < kMaxAccentLights; ++i) {
        profile.accentLights.push_back(proceduralAccentForRenderer(lights[i]));
    }
}

} // namespace mdojo
