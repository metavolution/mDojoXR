#pragma once

#include "mgfx/SceneTargetShape.h"

#include <cstdint>

#include <vulkan/vulkan.h>

namespace mgfx {

// A failed presentation-target generation is unsafe to record against. Keep
// the retry rule as a tiny value type so Engine's pre-recording decision is
// testable without constructing Vulkan resources: the same extent/shape stays
// suspended, while a later resize or scene shape change is an explicit fresh attempt.
struct RenderTargetRebuildState {
    bool blocked = false;
    std::uint64_t blockedPresentationGeneration = 0;
    std::uint64_t blockedSwapchainGeneration = 0;
    VkExtent2D blockedExtent = {0, 0};
    VkExtent2D blockedPresentationExtent = {0, 0};
    VkExtent2D blockedSceneExtent = {0, 0};
    SceneTargetShape blockedSceneShape{};
    bool hasBlockedSceneShape = false;

    [[nodiscard]] constexpr bool blocks(std::uint64_t requestedGeneration,
                                        VkExtent2D requestedExtent,
                                        VkExtent2D requestedSceneExtent = {0, 0}) const noexcept {
        return blocked && requestedGeneration == blockedPresentationGeneration &&
               requestedExtent.width == blockedExtent.width &&
               requestedExtent.height == blockedExtent.height &&
               requestedSceneExtent.width == blockedSceneExtent.width &&
               requestedSceneExtent.height == blockedSceneExtent.height;
    }

    [[nodiscard]] constexpr bool blocks(std::uint64_t requestedGeneration,
                                        VkExtent2D requestedPresentationExtent,
                                        const SceneTargetShape& requestedSceneShape) const noexcept {
        if (!blocked || requestedGeneration != blockedSwapchainGeneration ||
            requestedPresentationExtent.width != blockedPresentationExtent.width ||
            requestedPresentationExtent.height != blockedPresentationExtent.height) {
            return false;
        }
        if (hasBlockedSceneShape) {
            return requestedSceneShape == blockedSceneShape;
        }
        const auto reqExt = requestedSceneShape.valid() ? requestedSceneShape.viewExtents[0] : VkExtent2D{};
        return reqExt.width == blockedSceneExtent.width &&
               reqExt.height == blockedSceneExtent.height;
    }

    [[nodiscard]] constexpr bool blocks(VkExtent2D requestedExtent) const noexcept {
        return blocks(0, requestedExtent);
    }

    constexpr void block(std::uint64_t failedGeneration, VkExtent2D failedExtent,
                         VkExtent2D failedSceneExtent = {0, 0}) noexcept {
        blocked = true;
        blockedPresentationGeneration = failedGeneration;
        blockedSwapchainGeneration = failedGeneration;
        blockedExtent = failedExtent;
        blockedPresentationExtent = failedExtent;
        blockedSceneExtent = failedSceneExtent;
        blockedSceneShape = {};
        blockedSceneShape.viewExtents[0] = failedSceneExtent;
        hasBlockedSceneShape = false;
    }

    constexpr void block(std::uint64_t failedGeneration,
                         VkExtent2D failedPresentationExtent,
                         const SceneTargetShape& failedSceneShape) noexcept {
        blocked = true;
        blockedPresentationGeneration = failedGeneration;
        blockedSwapchainGeneration = failedGeneration;
        blockedExtent = failedPresentationExtent;
        blockedPresentationExtent = failedPresentationExtent;
        blockedSceneExtent = failedSceneShape.valid() ? failedSceneShape.viewExtents[0] : VkExtent2D{};
        blockedSceneShape = failedSceneShape;
        hasBlockedSceneShape = true;
    }

    constexpr void block(VkExtent2D failedExtent) noexcept { block(0, failedExtent); }

    constexpr void clear() noexcept {
        blocked = false;
        blockedPresentationGeneration = 0;
        blockedSwapchainGeneration = 0;
        blockedExtent = {0, 0};
        blockedPresentationExtent = {0, 0};
        blockedSceneExtent = {0, 0};
        blockedSceneShape = {};
        hasBlockedSceneShape = false;
    }
};

}  // namespace mgfx
