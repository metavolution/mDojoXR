#pragma once

#include "mgfx/PresentationAttachmentPolicy.h"

namespace mgfx {

// Composite MSAA supports a conservative HZB observation and retained raster
// scopes. Post surface depth, normal/motion resolves and intermediate media
// still need separate recipes; reject rather than drop their consumers.
[[nodiscard]] constexpr bool compositeMsaaSupportsQuality(
        const RenderQuality& quality) noexcept {
    if (quality.compositeRenderMode != CompositeRenderMode::Uniform &&
        quality.compositeRenderMode != CompositeRenderMode::OpaqueMsaa) return false;
    if (quality.compositeRenderMode == CompositeRenderMode::OpaqueMsaa &&
        (quality.presentationPath != PresentationPath::HdrComposite || quality.compositeSamples != 4U)) return false;
    if (quality.compositeSamples == 1U) return true;
    if (quality.compositeSamples != 4U) return false;
    const auto attachments = resolvePresentationAttachmentPlan(quality);
    return !attachments.normalGBuffer && !attachments.velocityBuffer &&
           !quality.ambientOcclusionEnabled &&
           !quality.volumetricLightingEnabled &&
           !quality.clusteredVolumetricFogEnabled && !quality.contactShadowsEnabled;
}

} // namespace mgfx
