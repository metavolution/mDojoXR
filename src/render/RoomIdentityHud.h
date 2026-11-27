#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "mgfx/Drawable.h"
#include "render/DojoHud.h"
#include "render/procedural/Room02sRecipe.h"

namespace mdojo {

// Use the live presenter's source identity: for procedural rooms this is the
// effective URI, including any recipe values resolved during admission.
inline void drawRoomIdentityHud(mgfx::Drawable& draw, std::string_view source,
                                std::uint32_t width, std::uint32_t height,
                                std::string_view effectiveRoom = {}) {
    if (width == 0 || height == 0) return;
    if (source.empty()) source = "unspecified (no room source available)";

    std::string_view room = source;
    const auto scheme = room.find("://");
    if (scheme != std::string_view::npos) {
        room.remove_prefix(scheme + 3);
        room = room.substr(0, room.find_first_of("/?"));
    } else {
        const auto slash = room.find_last_of("/\\");
        if (slash != std::string_view::npos) room.remove_prefix(slash + 1);
    }
    if (const auto namedRoom = procedural::room02sName(source); !namedRoom.empty())
        room = namedRoom;
    if (!effectiveRoom.empty()) room = effectiveRoom;
    if (room.empty()) room = "unknown";

    constexpr float size = 20.0f;
    constexpr float lineHeight = 25.0f;
    const float availableWidth = std::max(1.0f, static_cast<float>(width) - 2.0f * hud::kMarginPx);
    const auto columns = std::max<std::size_t>(1, static_cast<std::size_t>(
        availableWidth / (size * hud::kGlyphAspect)));
    const auto rows = [columns](std::string_view text) {
        return text.size() / columns + (text.size() % columns != 0);
    };
    // Count wrapped rows first so the final source line stays at the bottom
    // margin. Longer recipe URIs grow upward instead of running off-screen.
    const auto rowCount = 2 + rows(room) + rows(source);
    constexpr float bottomMargin = 12.0f;
    const float blockHeight = static_cast<float>(rowCount - 1) * lineHeight + size;
    float y = std::max(0.0f, static_cast<float>(height) - bottomMargin - blockHeight);
    const auto line = [&](std::string_view text) {
        draw.drawText(text, {hud::kMarginPx + 1.0f, y + 1.0f}, size,
                      {0.0f, 0.0f, 0.0f, 1.0f});
        draw.drawText(text, {hud::kMarginPx, y}, size,
                      {1.0f, 1.0f, 1.0f, 1.0f});
        y += lineHeight;
    };
    const auto wrapped = [&](std::string_view text) {
        while (!text.empty()) {
            const auto count = std::min(columns, text.size());
            line(text.substr(0, count));
            text.remove_prefix(count);
        }
    };
    line("ROOM:");
    wrapped(room);
    line("RECIPE / SOURCE:");
    wrapped(source);
}

}  // namespace mdojo
