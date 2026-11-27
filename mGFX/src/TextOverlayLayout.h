#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

namespace mgfx::text_overlay {

enum class Scope : std::uint8_t { OutputGlobal, ViewLocal };
struct Bounds { float minX, minY, maxX, maxY; };
struct Rect { std::int32_t x, y; std::uint32_t width, height; };
struct Playback { Rect viewport, scissor; };

// Instances are packed in the batch's pixel domain. Global desktop batches
// use the complete framebuffer viewport but are clipped to this view's actual
// output rectangle. Thus a glyph crossing an SBS seam has one visible piece
// in each view, without scaling or drawing either pixel twice.
[[nodiscard]] inline std::optional<Playback> playback(
    Scope scope, std::uint32_t batchView, std::uint32_t currentView,
    std::uint32_t packedWidth, std::uint32_t packedHeight, Bounds bounds,
    Rect view, bool sameDesktopTarget) noexcept {
    if (scope == Scope::ViewLocal && batchView != currentView) return std::nullopt;
    if (scope == Scope::OutputGlobal && !sameDesktopTarget) return std::nullopt;
    if (!packedWidth || !packedHeight || !view.width || !view.height || view.x < 0 || view.y < 0 ||
        !std::isfinite(bounds.minX) || !std::isfinite(bounds.minY) ||
        !std::isfinite(bounds.maxX) || !std::isfinite(bounds.maxY)) return std::nullopt;
    // View-local packing must match the exact target selected for playback.
    if (scope == Scope::ViewLocal && (packedWidth != view.width || packedHeight != view.height)) return std::nullopt;
    const std::int64_t ox = scope == Scope::ViewLocal ? view.x : 0;
    const std::int64_t oy = scope == Scope::ViewLocal ? view.y : 0;
    const auto lower = [](float value, std::uint32_t limit) {
        return static_cast<std::int64_t>(std::clamp(std::floor(static_cast<double>(value)) - 2.0, 0.0, static_cast<double>(limit)));
    };
    const auto upper = [](float value, std::uint32_t limit) {
        return static_cast<std::int64_t>(std::clamp(std::ceil(static_cast<double>(value)) + 2.0, 0.0, static_cast<double>(limit)));
    };
    const std::int64_t left = std::max<std::int64_t>(view.x, ox + lower(bounds.minX, packedWidth));
    const std::int64_t top = std::max<std::int64_t>(view.y, oy + lower(bounds.minY, packedHeight));
    const std::int64_t right = std::min<std::int64_t>(std::int64_t(view.x) + view.width, ox + upper(bounds.maxX, packedWidth));
    const std::int64_t bottom = std::min<std::int64_t>(std::int64_t(view.y) + view.height, oy + upper(bounds.maxY, packedHeight));
    if (right <= left || bottom <= top || left > std::numeric_limits<std::int32_t>::max() ||
        top > std::numeric_limits<std::int32_t>::max()) return std::nullopt;
    return Playback{{static_cast<std::int32_t>(ox), static_cast<std::int32_t>(oy), packedWidth, packedHeight},
                    {static_cast<std::int32_t>(left), static_cast<std::int32_t>(top),
                     static_cast<std::uint32_t>(right-left), static_cast<std::uint32_t>(bottom-top)}};
}
} // namespace mgfx::text_overlay
