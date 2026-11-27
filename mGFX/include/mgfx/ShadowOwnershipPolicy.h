#pragma once

// Cascaded shadow targets and the optional multi-light atlas are allocated at
// engine construction.  Keep their runtime consumers on one immutable policy
// so a mutable quality request cannot schedule or bind resources that do not
// exist in the live renderer.

#include <cstdint>

#include "mgfx/RenderQuality.h"

namespace mgfx {

struct ShadowOwnershipPlan {
    bool cascadedShadows = false;
    bool shadowAtlas = false;
    // Construction input retained so drift evaluation does not consult the
    // mutable engine configuration for whether an atlas can exist.
    bool shadowAtlasCapacity = false;
};

[[nodiscard]] constexpr ShadowOwnershipPlan
resolveShadowOwnershipWithCapacity(const RenderQuality& quality,
                                   bool shadowAtlasCapacity) noexcept {
    const bool cascadedShadows = quality.shadowsEnabled;
    return {
        .cascadedShadows = cascadedShadows,
        .shadowAtlas = cascadedShadows && quality.shadowAtlasEnabled && shadowAtlasCapacity,
        .shadowAtlasCapacity = shadowAtlasCapacity,
    };
}

[[nodiscard]] constexpr ShadowOwnershipPlan
resolveShadowOwnershipPlan(const RenderQuality& quality,
                           std::uint32_t shadowAtlasSize = 2) noexcept {
    // A 2x2 atlas is the minimum that gives every tile a nonempty viewport.
    return resolveShadowOwnershipWithCapacity(quality, shadowAtlasSize >= 2);
}

}  // namespace mgfx
