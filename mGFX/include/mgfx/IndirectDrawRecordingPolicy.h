#pragma once

#include <cstdint>
#include <limits>

namespace mgfx {

// Construction-owned CPU recording policy, independent of Vulkan capabilities.
// One logical batch may require many native calls when multi-draw is unavailable.
struct IndirectDrawRecordingPolicy {
    // Positive maximum per dispatcher invocation, not a whole-frame/GPU budget.
    // Excess work is refused as a whole, never silently truncated.
    std::uint32_t maxCallsPerBatch = 4096U;

    // Inverse of ceil(drawCount / commandsPerCall) <= maxCallsPerBatch.
    // Widen before multiplying; saturate at the native draw-count type's limit.
    // Zero capacity stays unavailable rather than inventing device support.
    [[nodiscard]] constexpr std::uint32_t maxDrawCount(
        std::uint32_t commandsPerCall) const noexcept {
        const auto capacity = std::uint64_t{commandsPerCall} * maxCallsPerBatch;
        constexpr auto maximum = std::numeric_limits<std::uint32_t>::max();
        return capacity > maximum ? maximum : static_cast<std::uint32_t>(capacity);
    }
};

} // namespace mgfx
