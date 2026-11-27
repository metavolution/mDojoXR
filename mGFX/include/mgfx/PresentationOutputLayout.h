#pragma once

#include <cstdint>

namespace mgfx {

// A generation promise about native output ownership, not an acquired image.
// Unknown keeps the historical desktop API free to alternate mono and SBS;
// it cannot authorize a direct graph whose eye scope clears the whole output.
enum class PresentationOutputLayout : std::uint8_t {
    Unknown = 0,
    SingleView,
    IndependentXrViews,
    SharedViewports,
};

[[nodiscard]] constexpr bool supportsDirectOutputLayout(
        PresentationOutputLayout layout) noexcept {
    return layout == PresentationOutputLayout::SingleView ||
           layout == PresentationOutputLayout::IndependentXrViews;
}

}  // namespace mgfx
