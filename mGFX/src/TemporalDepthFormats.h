#pragma once

#include "mgfx/TemporalDepthHistory.h"
#include <vulkan/vulkan.h>

namespace mgfx {

[[nodiscard]] constexpr VkFormat temporalVelocityFormat(TemporalDepthHistoryMode mode) noexcept {
    return mode == TemporalDepthHistoryMode::PackedMotion
        ? VK_FORMAT_R32G32B32A32_SFLOAT : VK_FORMAT_R16G16_SFLOAT;
}

} // namespace mgfx
