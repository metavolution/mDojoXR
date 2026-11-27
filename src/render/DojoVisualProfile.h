#pragma once

// Product visual calibration shared by every presentation transport.
//
// This is intentionally *not* a renderer-quality preset. It contains the
// authored atmosphere/direct-light composition and exposure that identify the
// dojo visually. Mobile/Desktop Low/High still decide which renderer resources
// and scene budgets are admitted; WSI/OpenXR decide only how frames reach the
// display/compositor.

#include <array>
#include <vector>

#include "mgfx/pbr/Atmosphere.h"
#include "mgfx/pbr/Light.h"

namespace mdojo {

struct DojoVisualProfile {
    float exposure = 0.95f;
    mgfx::pbr::Atmosphere atmosphere{};
    // Authored intent contains only the dojo rig. The renderer owns its much
    // larger slot registry; copying that into recipes can exhaust Android stacks.
    std::array<mgfx::pbr::LightDescriptor, 2> lights{};
    // Optional scene-specific punctual/bounce accent lights (e.g. rooted glowing
    // flower colonies in the procedural Forest Lichtung room). Empty by default.
    std::vector<mgfx::pbr::LightDescriptor> accentLights{};
};

[[nodiscard]] inline DojoVisualProfile dojoVisualProfile() {
    using namespace mgfx;

    DojoVisualProfile profile{};
    // Preserve the dark orbital exterior. The room receives its brightness
    // from the explicitly authored direct-light rig below, rather than a
    // broad ambient path that lower quality tiers intentionally do not own.
    profile.atmosphere.horizonTint   = math::vec3(0.10f, 0.11f, 0.17f);
    profile.atmosphere.zenithTint    = math::vec3(0.02f, 0.03f, 0.07f);
    profile.atmosphere.groundTint    = math::vec3(0.05f, 0.06f, 0.09f);
    profile.atmosphere.worldRadiance = 0.30f;

    auto& key = profile.lights[0];
    key.kind                = pbr::LightKind::Directional;
    key.positionOrDirection = math::vec3(0.55f, -0.55f, -0.65f);
    key.color               = math::vec3(1.0f, 0.94f, 0.82f);
    key.radiance            = 3.6f;

    auto& fill = profile.lights[1];
    fill.kind                = pbr::LightKind::Directional;
    fill.positionOrDirection = math::vec3(-0.6f, -0.35f, 0.7f);
    fill.color               = math::vec3(0.45f, 0.62f, 1.0f);
    fill.radiance            = 2.0f;
    return profile;
}

} // namespace mdojo
