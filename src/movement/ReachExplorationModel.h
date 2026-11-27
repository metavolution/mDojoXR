#pragma once

#include <bit>
#include <cstdint>

namespace mdojo {

// Copied presentation facts, never a second coverage accumulator. Bits are
// band-major: low/mid/high/overhead, each ordered left -> front -> right.
// Source history covers all contributing observation intervals, including
// warm-up; a later live frame cannot relabel a simulated map as XR evidence.
struct ReachExplorationModel {
    static constexpr int kSectorsPerBand = 5;
    static constexpr int kBands = 4;
    static constexpr int kCells = kSectorsPerBand * kBands;
    static constexpr uint32_t kCellMask = (uint32_t{1} << kCells) - 1;
    static constexpr uint8_t kLiveSource = 1;
    static constexpr uint8_t kSyntheticSources = 0x0e;
    static constexpr uint8_t kKnownSources = kLiveSource | kSyntheticSources;

    uint32_t coveredMask = 0;
    uint8_t sourceMask = 0;
    bool available = false;
    bool ready = false;

    [[nodiscard]] int coveredCells() const noexcept {
        return std::popcount(coveredMask & kCellMask);
    }
    [[nodiscard]] int coveredInBand(int band) const noexcept {
        if (band < 0 || band >= kBands) return 0;
        return std::popcount((coveredMask >> (band * kSectorsPerBand)) & 0x1fu);
    }
    [[nodiscard]] bool complete() const noexcept {
        return available && ready && coveredCells() == kCells;
    }
    [[nodiscard]] const char* sourceLabel() const noexcept {
        if (sourceMask == 0 || (sourceMask & ~kKnownSources) != 0) return nullptr;
        const bool live = (sourceMask & kLiveSource) != 0;
        const bool simulated = (sourceMask & kSyntheticSources) != 0;
        return live ? (simulated ? "MIX" : "XR") : "SIM";
    }
};

}  // namespace mdojo
