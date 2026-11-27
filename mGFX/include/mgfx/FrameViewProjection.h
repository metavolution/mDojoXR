#pragma once

#include "mgfx/FrameViews.h"

#include <cmath>
#include <optional>

namespace mgfx {

// Project an immutable raster-view candidate to that view's output pixels.
// Origin is top-left, +Y down. A positive-height Vulkan viewport maps NDC Y
// with the same sign; perspectiveVk already provides the world-up Y flip.
// Output is eye-local (no desktop side-by-side offset) and includes raster jitter.
// XY outside the viewport remains available for caller clipping. Invalid/behind/
// near/far-clipped points return empty. This is not visibility or presentation proof.
[[nodiscard]] inline std::optional<math::vec2> projectToOutputPixels(
    const FrameView& view, const math::vec3& world) noexcept {
    if (!view.outputExtent.width || !view.outputExtent.height
        || !std::isfinite(world.x) || !std::isfinite(world.y) || !std::isfinite(world.z))
        return {};
    const auto clip = view.viewProjection * math::vec4(world, 1.0f);
    if (!std::isfinite(clip.x) || !std::isfinite(clip.y)
        || !std::isfinite(clip.z) || !std::isfinite(clip.w)
        || clip.w <= 1.0e-6f || clip.z < 0.0f || clip.z > clip.w) return {};
    const math::vec2 pixel(
        (clip.x / clip.w * 0.5f + 0.5f) * float(view.outputExtent.width),
        (clip.y / clip.w * 0.5f + 0.5f) * float(view.outputExtent.height));
    if (!std::isfinite(pixel.x) || !std::isfinite(pixel.y)) return {};
    return pixel;
}

} // namespace mgfx
