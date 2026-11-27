#pragma once

#include <cstdint>

#include <vulkan/vulkan.h>

namespace mgfx {

struct PresentationSurfaceState {
    union {
        std::uint64_t generation = 0;
        std::uint64_t swapchainGeneration;
    };
    VkExtent2D extent = {0, 0};
    VkFormat colorFormat = VK_FORMAT_UNDEFINED;
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;

    [[nodiscard]] constexpr bool drawable() const noexcept {
        return generation != 0 && extent.width != 0 && extent.height != 0;
    }
};

struct PresentationRefreshDecision {
    union {
        bool generationChanged = false;
        bool swapchainReplaced;
    };
    bool extentChanged = false;
    bool depthFormatChanged = false;
    bool colorFormatChanged = false;

    [[nodiscard]] constexpr bool requiresTargetRecreation() const noexcept {
        return extentChanged || depthFormatChanged;
    }

    [[nodiscard]] constexpr bool requiresPipelineRebuild() const noexcept {
        return colorFormatChanged || depthFormatChanged;
    }
};

[[nodiscard]] constexpr PresentationRefreshDecision resolvePresentationRefresh(
        const PresentationSurfaceState& accepted,
        const PresentationSurfaceState& current) noexcept {
    return {
        .generationChanged = current.generation != accepted.generation,
        .extentChanged = current.extent.width != accepted.extent.width ||
                         current.extent.height != accepted.extent.height,
        .depthFormatChanged = accepted.depthFormat != VK_FORMAT_UNDEFINED &&
                              current.depthFormat != accepted.depthFormat,
        .colorFormatChanged = accepted.colorFormat != VK_FORMAT_UNDEFINED &&
                              current.colorFormat != accepted.colorFormat,
    };
}

// Narrow source-compatible predicate retained for existing callers.
struct PresentationResizeDecision {
    bool extentChanged = false;

    [[nodiscard]] constexpr bool requiresTargetRecreation() const noexcept {
        return extentChanged;
    }
};

struct PresentationResourceRefresh {
    bool postProcessTargetsChanged = false;
    bool sceneTargetsChanged = false;

    [[nodiscard]] constexpr bool requiresViewDescriptorRefresh() const noexcept {
        return postProcessTargetsChanged || sceneTargetsChanged;
    }
};

}  // namespace mgfx
