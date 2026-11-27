#pragma once

#include <cstdint>

namespace mgfx {

// FrameLoop owns the actual cadence and therefore the only slot count that can
// index a FrameContext. Engine configuration remains a useful construction
// request/fallback, but it must never size per-frame resources differently
// from the loop that will address them. The final fallback keeps this policy
// total for lightweight callers; FrameLoop itself already normalizes zero to
// one.
constexpr std::uint32_t resolveFrameSlotCount(
    std::uint32_t configuredSlots,
    std::uint32_t frameLoopSlots) noexcept {
    if (frameLoopSlots != 0) return frameLoopSlots;
    return configuredSlots != 0 ? configuredSlots : 1;
}

} // namespace mgfx
