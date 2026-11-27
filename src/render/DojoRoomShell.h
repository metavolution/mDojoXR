#pragma once

// CPU-side procedural room shell.
//
// The procedural room intentionally enters the same canonical scene-preparation
// path as imported content: metric UVs, explicit tangent frames, semantic
// surface metadata -> SceneStyle -> Engine::adopt. This keeps one material/
// texture publication model and makes the shared scene-style recipe genuinely
// reusable across imported and generated architecture.

#include "mgfx/scene/Scene.h"
#include "render/DojoSceneLayout.h"

namespace mdojo {

struct RoomShellParams {
    mgfx::math::vec4 wallColor =
        mgfx::math::vec4(0.26f, 0.28f, 0.34f, 1.0f);  // cool gray authored colour
};

// Produces one draw surface containing left/right/back walls. UV coordinates
// are metric (one UV unit per metre), so a repeatable style texture has stable
// physical scale. The floor remains the dedicated dojo deck and the ceiling/
// camera side remain open by design.
[[nodiscard]] mgfx::scene::Scene buildDojoRoomShellScene(
    const DojoRoomEnvelope& envelope,
    const RoomShellParams& params = {});

}  // namespace mdojo
