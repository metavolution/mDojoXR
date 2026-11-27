#pragma once

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string_view>

namespace mdojo {

// Startup presentation intent only. Quality and session policy do not select
// a theme; replacement generations retain this independently owned choice.
enum class SceneTheme : std::uint8_t { Off, Solarpunk, Winter };

[[nodiscard]] constexpr std::string_view sceneThemeName(SceneTheme theme) noexcept {
    switch (theme) {
        case SceneTheme::Off: return "off";
        case SceneTheme::Solarpunk: return "solarpunk";
        case SceneTheme::Winter: return "winter";
    }
    return "invalid";
}

[[nodiscard]] inline bool parseSceneTheme(std::string_view token, SceneTheme& out) noexcept {
    if (token == "off") out = SceneTheme::Off;
    else if (token == "solarpunk") out = SceneTheme::Solarpunk;
    else if (token == "winter") out = SceneTheme::Winter;
    else return false; // Invalid input preserves the previous valid selection.
    return true;
}

[[nodiscard]] inline std::filesystem::path resolveSceneThemePath(
    std::string_view assetDirectory, SceneTheme theme) {
    const char* file = nullptr;
    switch (theme) {
        case SceneTheme::Off: return {}; // Empty path explicitly disables preparation.
        case SceneTheme::Solarpunk: file = "solarpunk-temple.json"; break;
        case SceneTheme::Winter: file = "winter-festive.json"; break;
        default: throw std::invalid_argument("invalid scene theme selection");
    }
    return std::filesystem::path(assetDirectory) / "styles" / file;
}

} // namespace mdojo
