#pragma once

#include <cstdint>
#include <optional>

#include "movement/ReachExplorationModel.h"

namespace mdojo {

// Body-relative front-envelope coordinates, not a target or a rule command.
struct ReachExplorationArea {
    uint8_t band = 0;
    uint8_t sectorSlot = 0; // left, front-left, front, front-right, right
};

// A pure display choice over completed coverage. Using visited bits rather than
// partial dwell keeps the cue stable until an area crosses the existing threshold.
// No history, clock, allocation or coordinate remapping belongs to presentation.
[[nodiscard]] inline std::optional<ReachExplorationArea> nextReachExplorationArea(
    const ReachExplorationModel& model) noexcept {
    static_assert(ReachExplorationModel::kBands == 4 &&
                  ReachExplorationModel::kSectorsPerBand == 5);
    if (!model.available || !model.ready || model.sourceLabel() == nullptr) return std::nullopt;

    // Balance bands first; authored ties start mid, then low, high and overhead.
    constexpr int bands[] = {1, 0, 2, 3};
    constexpr int sectors[] = {2, 1, 3, 0, 4};
    int selectedBand = -1;
    int fewest = ReachExplorationModel::kSectorsPerBand;
    for (int band : bands) {
        const int covered = model.coveredInBand(band);
        if (covered < fewest) {
            selectedBand = band;
            fewest = covered;
        }
    }
    if (selectedBand < 0) return std::nullopt; // Complete map, no invented next goal.
    for (int slot : sectors) {
        const auto bit = uint32_t{1} <<
            (selectedBand * ReachExplorationModel::kSectorsPerBand + slot);
        if ((model.coveredMask & bit) == 0) {
            return ReachExplorationArea{static_cast<uint8_t>(selectedBand),
                                        static_cast<uint8_t>(slot)};
        }
    }
    return std::nullopt;
}

} // namespace mdojo
