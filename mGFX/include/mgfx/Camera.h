#pragma once

#include "mgfx/math/Types.h"
#include "mgfx/pbr/CameraSnapshot.h"

namespace mgfx {

// Camera the engine drives the per-frame ViewBlock from. The aspect ratio
// is computed from the live framebuffer extent at draw time; you only
// supply the eye/target/up/fov.
struct Camera {
    math::vec3 eye      = math::vec3(0.0f, 1.5f, 4.5f);
    math::vec3 target   = math::vec3(0.0f);
    math::vec3 up       = math::vec3(0.0f, 1.0f, 0.0f);
    float       fovYRad = 0.872665f;          // 50°
    float       znear   = 0.1f;
    float       zfar    = 100.0f;
    // App navigation applied to rendering only; compositor poses stay native.
    math::mat4 xrWorldFromTracking{1.0f};
};

// Bridge from the pbr/ camera layer to the engine camera parameter.
//
// `pbr::CameraPose` (P2) and `Engine::Camera` (app layer) are field-isomorphic
// by design — keeping them in separate structs preserves P2 layering so the
// pbr/ schedule family has no Engine.h dependency. This converter lives here in
// the engine namespace as a free function (not a CameraPose converting
// constructor) so the dependency arrow stays strictly downward.
inline Camera toEngineCamera(const pbr::CameraPose& p) noexcept {
    return Camera{ p.eye, p.target, p.up, p.fovYRad, p.znear, p.zfar };
}

} // namespace mgfx
