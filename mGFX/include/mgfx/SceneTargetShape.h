#pragma once

#include "mgfx/PresentationResourceKey.h"

#include <array>
#include <cstdint>
#include <stdexcept>
#include <vulkan/vulkan.h>

namespace mgfx {

// Value-only description of the internal scene raster family for one renderer
// generation. Presentation can expose up to kMaxViews, and each view may own a
// different internal extent. The shape carries no Vulkan handles and is safe to
// compute before any candidate resource allocation begins.
struct SceneTargetShape {
    std::uint32_t viewCount = 0;
    std::array<VkExtent2D, PresentationResourceKey::kMaxViews> viewExtents{};

    [[nodiscard]] constexpr bool valid() const noexcept {
        if (viewCount == 0 || viewCount > PresentationResourceKey::kMaxViews) {
            return false;
        }
        for (std::uint32_t view = 0; view < viewCount; ++view) {
            if (viewExtents[view].width == 0 || viewExtents[view].height == 0) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] VkExtent2D extent(std::uint32_t viewSlot) const {
        if (viewSlot >= viewCount) {
            throw std::out_of_range("SceneTargetShape view slot is outside the active view family");
        }
        return viewExtents[viewSlot];
    }

    // Resource owners keep fixed frame x kMaxViews storage because descriptor
    // layouts and indexing are intentionally stable across mono/stereo/XR
    // transitions. Inactive slots use a 1x1 allocation rather than inheriting
    // an arbitrary active-eye size, keeping dormant memory bounded.
    [[nodiscard]] constexpr VkExtent2D storageExtent(std::uint32_t viewSlot) const noexcept {
        if (!valid() || viewSlot >= PresentationResourceKey::kMaxViews) {
            return {};
        }
        return viewSlot < viewCount ? viewExtents[viewSlot] : VkExtent2D{1u, 1u};
    }

    friend constexpr bool operator==(const SceneTargetShape& lhs,
                                     const SceneTargetShape& rhs) noexcept {
        if (lhs.viewCount != rhs.viewCount) return false;
        for (std::uint32_t view = 0; view < lhs.viewCount; ++view) {
            if (lhs.viewExtents[view].width != rhs.viewExtents[view].width ||
                lhs.viewExtents[view].height != rhs.viewExtents[view].height) {
                return false;
            }
        }
        return true;
    }
};

} // namespace mgfx
