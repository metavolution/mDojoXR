#pragma once

#include <cstddef>

#include "mgfx/math/Types.h"

namespace mgfx::scene {

// CPU-authored instance record, also consumed as a 112-byte vertex binding.
// The owning scene object supplies the group transform and tint; adoption
// composes those once for resident static records. No GPU owner lives here.
struct InstanceData {
    math::mat4 model         = math::mat4(1.0f);                    // 64 B
    math::vec4 baseColorTint = math::vec4(1.0f);                    // 16 B
    // Negative x/y inherit material metallic/roughness. z holds opaque bits
    // for a skinning palette offset; it is not an ordinary floating-point value.
    // w normally supplies emission. Values <= -10000 are reserved for
    // non-emissive wind-sway instances: -10000 - maximum wind speed (m/s).
    // Color and both canonical shadow shaders decode the same bound.
    math::vec4 pbrOverride   = math::vec4(-1.0f, -1.0f, 0.0f, 0.0f);// 16 B (x=metallic, y=roughness, z=skinning, w=emission/wind bound)
    math::vec4 velocity      = math::vec4(0.0f);                    // 16 B
};

static_assert(sizeof(InstanceData) == 112,
              "InstanceData layout drift — instance vertex binding stride depends on this");
static_assert(offsetof(InstanceData, model)         ==  0, "");
static_assert(offsetof(InstanceData, baseColorTint) == 64, "");
static_assert(offsetof(InstanceData, pbrOverride)   == 80, "");
static_assert(offsetof(InstanceData, velocity)      == 96, "");

inline constexpr InstanceData kIdentityInstance{};

} // namespace mgfx::scene
