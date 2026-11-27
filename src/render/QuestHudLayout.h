#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include "mgfx/vk/Font.h"
#include "render/QuestHudComposition.h"

namespace mdojo {

struct QuestHudPlacement {
    float x, y, size, shadowOffset;
};

// Authored Quest 3 canvas. Uniform scaling preserves glyph aspect and keeps
// margins, line spacing and contrast shadows proportional to the output eye.
// This is presentation layout, not an angular/FOV or gameplay calibration.
[[nodiscard]] inline QuestHudPlacement questHudPlacement(
    const QuestHudLine& line, std::uint32_t width, std::uint32_t height,
    std::optional<mgfx::vk::TextHorizontalBounds> bounds = std::nullopt) noexcept {
    const float scale = std::min(static_cast<float>(width) / 1680.0f,
                                 static_cast<float>(height) / 1760.0f);
    QuestHudPlacement placement{line.x * scale, line.y * scale,
                                line.size * scale, 1.6f * scale};
    if (bounds && bounds->hasInk && std::isfinite(bounds->left) &&
        std::isfinite(bounds->right) && bounds->right >= bounds->left) {
        const float margin = 34.0f * scale;
        const float rightEdge = std::max(0.0f, static_cast<float>(width) -
                                         margin - placement.shadowOffset);
        const float negativeBearing = std::min(0.0f, bounds->left);
        const float span = bounds->right - negativeBearing;
        // Keep the original anchor when possible. If a glyph has a negative
        // bearing, move the anchor right just enough to protect the margin.
        if (bounds->right > 0.0f) {
            placement.size = std::min(placement.size,
                std::max(0.0f, rightEdge - placement.x) / bounds->right);
        }
        if (span > 0.0f) {
            placement.size = std::min(placement.size,
                std::max(0.0f, rightEdge - margin) / span);
        }
        placement.x = std::max(placement.x, margin - negativeBearing * placement.size);
    }
    return placement;
}

} // namespace mdojo
