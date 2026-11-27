#pragma once

#include "mgfx/PresentationExtentPolicy.h"

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <vulkan/vulkan.h>

namespace mgfx {

// Fixed scene scale is independent of presentation allocation. Do the multiply
// in double so even a large valid uint32 extent cannot round past its bound.
[[nodiscard]] inline VkExtent2D resolveSceneExtent(VkExtent2D output, float scale) {
    if (!validSceneRenderScale(scale)) {
        throw std::invalid_argument("scene render scale must be finite in [0.25, 1]");
    }
    if (output.width == 0 || output.height == 0) return {0, 0};
    return {
        std::max(1u, static_cast<std::uint32_t>(double(output.width) * scale)),
        std::max(1u, static_cast<std::uint32_t>(double(output.height) * scale)),
    };
}

}  // namespace mgfx
