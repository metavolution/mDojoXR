#pragma once

#include "mgfx/math/Types.h"
#include <array>
#include <cstddef>
#include <cstdint>

namespace mgfx {
// Renderer packet/description ABI without native resource ownership. CPU
// preparation may measure these exact layouts without depending on Vulkan.
// The renderer consumes already evaluated cells. It owns no language, random
// generator or clock; a content producer samples those once for both eyes.
struct alignas(16) DigitalPanelCell {
    std::uint32_t glyphIndex = 0;
    float intensity = 0;
    std::uint32_t reserved0 = 0, reserved1 = 0;
};
static_assert(sizeof(DigitalPanelCell)==16 && offsetof(DigitalPanelCell,intensity)==4);

struct DigitalPanelDescription {
    std::uint32_t columns=16, rows=24, glyphCount=16;
    std::uint32_t atlasColumns=8, atlasRows=8, cellPixels=16, gutterPixels=4;
    float safeMaxLod=2;
    math::vec3 foreground{.25f,.8f,.55f}, background{.002f,.008f,.005f};
    std::uint64_t contentId=0; // nonzero artifact-bound identity, not a shader field
};

// Exact std430 packet shared with mesh_digital_panel.frag. Existing mesh,
// instance, material and push-constant ABIs remain untouched.
struct alignas(16) DigitalPanelHeader {
    std::array<std::uint32_t,4> grid{};
    math::vec4 atlas{}, foreground{}, background{}, motion{};
};
static_assert(sizeof(DigitalPanelHeader)==80 && offsetof(DigitalPanelHeader,atlas)==16 &&
              offsetof(DigitalPanelHeader,foreground)==32 && offsetof(DigitalPanelHeader,background)==48 &&
              offsetof(DigitalPanelHeader,motion)==64);
} // namespace mgfx
