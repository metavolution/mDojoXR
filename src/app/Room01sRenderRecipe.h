#pragma once

#include <cstdint>
#include <string_view>

namespace mdojo {

// Cold product intent for the independent optimization room. Auto preserves
// existing profile/detail/glow behavior. Explicit recipes affect Mobile only;
// Desktop keeps its existing envelope while retaining intent for a toggle back.
enum class Room01sRenderRecipe : std::uint8_t {
    Auto,
    CompositeFxaa,
    Direct2,
    Direct4,
};

[[nodiscard]] constexpr std::string_view room01sRenderRecipeName(
    Room01sRenderRecipe recipe) noexcept {
    switch (recipe) {
        case Room01sRenderRecipe::Auto: return "auto";
        case Room01sRenderRecipe::CompositeFxaa: return "composite-fxaa";
        case Room01sRenderRecipe::Direct2: return "direct2";
        case Room01sRenderRecipe::Direct4: return "direct4";
    }
    return "invalid";
}

[[nodiscard]] inline bool parseRoom01sRenderRecipe(
    std::string_view text, Room01sRenderRecipe& out) noexcept {
    if (text == "auto") out = Room01sRenderRecipe::Auto;
    else if (text == "composite-fxaa") out = Room01sRenderRecipe::CompositeFxaa;
    else if (text == "direct2") out = Room01sRenderRecipe::Direct2;
    else if (text == "direct4") out = Room01sRenderRecipe::Direct4;
    else return false;
    return true;
}

} // namespace mdojo
