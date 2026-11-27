#pragma once

#include <cstdint>
#include <vector>

namespace quest3_room {

// Display-sRGB encoded RGBA8, tightly packed in top-left-origin row order.
// Upload as an sRGB color texture. Generate mipmaps in linear light if the
// display can be minified; a single level is sufficient at native resolution.
struct TestPattern {
    static constexpr std::uint32_t width = 1024;
    static constexpr std::uint32_t height = 768;
    std::vector<std::uint8_t> rgba;
};

// Deterministic, static calibration content intended for cold setup only.
[[nodiscard]] TestPattern makeClassicTestCard();

} // namespace quest3_room
