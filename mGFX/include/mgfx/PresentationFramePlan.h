#pragma once

#include "mgfx/PresentationExtentPolicy.h"
#include "mgfx/SceneTargetShape.h"

#include <array>
#include <cstdint>

namespace mgfx {

// Immutable value passed from presentation admission into command recording.
//
// It deliberately keeps requested and effective raster domains separate:
// transactional target preparation may fail while a compatible previously
// published generation remains usable.  Recording must consume only the
// effective shape/generation, while diagnostics/policy may still inspect the
// request that led to it.
struct PresentationFramePlan {
    PresentationLayout layout = PresentationLayout::DesktopMono;
    std::uint32_t viewCount = 0;
    float requestedSceneRenderScale = 1.0f;
    float effectiveSceneRenderScale = 1.0f;
    std::array<PresentationExtent, kMaxPresentationViews> outputExtents{};
    SceneTargetShape requestedSceneShape{};
    SceneTargetShape effectiveSceneShape{};
    std::uint64_t targetGeneration = 0;

    [[nodiscard]] constexpr bool valid() const noexcept {
        if (targetGeneration == 0 || viewCount == 0 ||
            viewCount > kMaxPresentationViews ||
            requestedSceneShape.viewCount != viewCount ||
            effectiveSceneShape.viewCount != viewCount ||
            !requestedSceneShape.valid() || !effectiveSceneShape.valid()) {
            return false;
        }
        for (std::uint32_t view = 0; view < viewCount; ++view) {
            if (!outputExtents[view].valid()) return false;
        }
        return true;
    }

    [[nodiscard]] constexpr bool usesRetainedGeneration() const noexcept {
        return requestedSceneRenderScale != effectiveSceneRenderScale ||
               requestedSceneShape != effectiveSceneShape;
    }

    [[nodiscard]] constexpr VkExtent2D sceneExtent(
        std::uint32_t view) const noexcept {
        return effectiveSceneShape.extent(view);
    }
};

} // namespace mgfx
