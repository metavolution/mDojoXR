#pragma once

#include <cstddef>

#include "mgfx/math/Types.h"

namespace mgfx::scene {

// Canonical CPU and renderer vertex layout. Its stride and offsets are part
// of the mesh shader input ABI.
struct Vertex {
    math::vec3 position;                              // local space
    math::vec3 normal;                                // local space
    math::vec2 uv;                                    // 0..1
    math::vec4 color   = math::vec4(1.0f);            // COLOR_0 (default white)
    math::vec4 tangent = math::vec4(1, 0, 0, 1);      // glTF tangent: xyz + handedness
    math::uvec4 joints = math::uvec4(0);              // JOINTS_0
    math::vec4  weights = math::vec4(0.0f);           // WEIGHTS_0
};
static_assert(sizeof(Vertex) == 96, "scene::Vertex must remain 96 bytes");
static_assert(offsetof(Vertex, position) ==  0, "");
static_assert(offsetof(Vertex, normal)   == 12, "");
static_assert(offsetof(Vertex, uv)       == 24, "");
static_assert(offsetof(Vertex, color)    == 32, "");
static_assert(offsetof(Vertex, tangent)  == 48, "");
static_assert(offsetof(Vertex, joints)   == 64, "");
static_assert(offsetof(Vertex, weights)  == 80, "");

} // namespace mgfx::scene
