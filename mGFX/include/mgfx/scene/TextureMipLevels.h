#pragma once

#include <cstdint>

namespace mgfx::scene {

// Number of levels in a complete 2D chain, including the base level.
[[nodiscard]] constexpr std::uint32_t fullTextureMipLevels(
    std::uint32_t width, std::uint32_t height) noexcept {
    if (width == 0 || height == 0) return 0;
    std::uint32_t levels = 1;
    while (width > 1 || height > 1) {
        width = width > 1 ? width / 2 : 1;
        height = height > 1 ? height / 2 : 1;
        ++levels;
    }
    return levels;
}

} // namespace mgfx::scene
