#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace mgfx::scene::detail {

struct Rgba8MipFootprint {
    std::size_t baseBytes = 0;
    std::size_t chainBytes = 0;
    std::uint32_t levels = 0;
};

// The legacy cooker stores tightly packed RGBA8 mip levels in one vector.
[[nodiscard]] inline Rgba8MipFootprint rgba8MipFootprint(
    std::uint32_t width, std::uint32_t height, bool mips) {
    if (!width || !height) throw std::invalid_argument("texture extent must be non-zero");
    Rgba8MipFootprint result{};
    constexpr auto max = std::numeric_limits<std::size_t>::max();
    for (;;) {
        if (std::size_t(width) > max / 4u || std::size_t(height) > max / (std::size_t(width) * 4u))
            throw std::overflow_error("texture mip footprint overflow");
        const auto bytes = std::size_t(width) * height * 4u;
        if (bytes > max - result.chainBytes) throw std::overflow_error("texture mip chain overflow");
        if (!result.levels) result.baseBytes = bytes;
        result.chainBytes += bytes;
        ++result.levels;
        if (!mips || (width == 1u && height == 1u)) return result;
        width = std::max(1u, width / 2u);
        height = std::max(1u, height / 2u);
    }
}

[[nodiscard]] inline std::size_t checkedWorkspaceAdd(std::size_t a, std::size_t b) {
    if (b > std::numeric_limits<std::size_t>::max() - a)
        throw std::overflow_error("texture preparation workspace overflow");
    return a + b;
}

} // namespace mgfx::scene::detail
