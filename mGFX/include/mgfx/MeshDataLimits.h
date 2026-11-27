#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>

namespace mgfx {

// Shared CPU/native mesh admission, independent of scene and Vulkan types.
// Check before narrowing a count or multiplying it by its element stride.
[[nodiscard]] inline constexpr bool meshElementCountFits(
        std::size_t count, std::size_t stride) noexcept {
    return count != 0 && stride != 0 &&
           count <= std::numeric_limits<std::uint32_t>::max() &&
           count <= std::numeric_limits<std::size_t>::max() / stride;
}

// Subtraction avoids overflow in first + count. Empty spans at the end remain
// valid zero-draw chunks; the whole mesh still requires nonzero element counts.
[[nodiscard]] inline constexpr bool meshIndexRangeFits(
        std::size_t total, std::size_t first, std::size_t count) noexcept {
    return first <= total && count <= total - first;
}

} // namespace mgfx
