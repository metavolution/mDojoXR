#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace mgfx {

// Presentation resources are private to one in-flight frame and one camera
// observation. World simulation is intentionally outside this key.
struct PresentationResourceKey {
    static constexpr std::uint32_t kMaxViews = 2;

    std::uint32_t frameSlot = 0;
    std::uint32_t viewSlot = 0;

    [[nodiscard]] std::size_t index(std::uint32_t framesInFlight) const {
        if (frameSlot >= framesInFlight || viewSlot >= kMaxViews) {
            throw std::out_of_range("PresentationResourceKey is outside the frame × view contract");
        }
        return static_cast<std::size_t>(frameSlot) * kMaxViews + viewSlot;
    }
};

} // namespace mgfx
