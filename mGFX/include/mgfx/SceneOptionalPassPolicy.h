#pragma once

// Scene-space effects have a three-stage lifecycle: construction, target/
// pipeline preparation, then graph registration. Resolve that policy once so
// an off feature has no wrapper or GPU ownership and no later stage can drift
// into treating a requested flag as an active pass.

#include "mgfx/RenderQuality.h"

namespace mgfx {

struct SceneOptionalPassPlan {
    bool variableRateShading = false;
    bool contactShadows = false;
    bool clusteredVolumetricFog = false;
    std::uint32_t contactShadowsResolutionDivisor = 1u;
};

// Retained SSCS recipe metadata; production admission currently blocks this
// pass until current-frame depth/lighting ordering is coherent. Ultra requests
// full native 1x1 HDR resolution; all other
// tiers (High, Standard, Mobile, Basic, Custom) use a 2x resolution divisor
// (quarter thread/pixel count) when those optional passes are enabled.
[[nodiscard]] constexpr std::uint32_t
resolveSceneOptionalPassResolutionDivisor(QualityTier tier) noexcept {
    return tier == QualityTier::Ultra ? 1u : 2u;
}

[[nodiscard]] constexpr SceneOptionalPassPlan
resolveSceneOptionalPassPlan(const RenderQuality& quality) noexcept {
    const std::uint32_t divisor =
        resolveSceneOptionalPassResolutionDivisor(quality.tier);
    return {
        // Scene rendering does not yet consume a shading-rate attachment.
        // Keep this false even for callers that supply unnormalized quality.
        .variableRateShading = false,
        .contactShadows = quality.contactShadowsEnabled,
        .clusteredVolumetricFog = quality.clusteredVolumetricFogEnabled,
        .contactShadowsResolutionDivisor =
            quality.contactShadowsEnabled ? divisor : 1u,
    };
}

}  // namespace mgfx
