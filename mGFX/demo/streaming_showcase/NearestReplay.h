#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <expected>
#include <limits>
#include <span>

#include "ReplayAdmission.h"

namespace streaming_showcase {

struct NearestReplayCandidate {
    mgfx::scene::SceneReplayCost cost{};
    double distanceSquared = 0;
    bool resident = false;
    bool active = false;
};

inline constexpr unsigned kMaxNearestReplayHysteresisPercent = 50;

struct NearestReplayPlan {
    std::size_t selectedCount = 0;
    mgfx::scene::SceneReplayCost total{};
};

enum class NearestReplayFailure { InvalidCapacity, InvalidDistance, InsufficientOutput, InvalidHysteresis, InvalidRadius };

[[nodiscard]] constexpr const char* nearestReplayFailureMessage(NearestReplayFailure failure) noexcept {
    switch (failure) {
    case NearestReplayFailure::InvalidCapacity: return "nearest replay capacity must be positive";
    case NearestReplayFailure::InvalidDistance: return "resident replay distance must be finite and nonnegative";
    case NearestReplayFailure::InsufficientOutput: return "nearest replay output is too small";
    case NearestReplayFailure::InvalidHysteresis: return "nearest replay hysteresis percent must be between 0 and 50";
    case NearestReplayFailure::InvalidRadius: return "nearest replay squared radius must be nonnegative and not NaN";
    }
    return "invalid nearest replay failure";
}

// Select a greedy nearest-first fit among resident chunks. This CPU policy does
// not change ownership or reserve queue resources. Active resident candidates get
// a distance preference when hysteresisPercent is nonzero; the caller manages
// that state. Their squared-distance priority is multiplied by ((100-P)/100)^2;
// equal priorities favor active candidates only when P is nonzero, then index.
// A hard squared radius filters caller-supplied raw distances before preference;
// the sample can use chunk origins or fitted AABBs. This is not a frustum test.
// Nonresident candidates are ignored. Output requires room for
// min(maxChunks, candidates.size()) indices, even if fewer candidates will fit.
// All failures leave the output untouched. The caller supplies disjoint input
// and output storage. Each scan selects an affordable chunk or stops, without
// heap or sorting workspace: O(N * (min(maxChunks, N) + 1)) time, N candidates.
[[nodiscard]] inline std::expected<NearestReplayPlan, NearestReplayFailure>
planNearestReplay(std::span<const NearestReplayCandidate> candidates,
                  const mgfx::scene::SceneReplayCost& limits,
                  std::size_t maxChunks,
                  std::span<std::size_t> selectedIndices,
                  unsigned hysteresisPercent = 0,
                  double maxDistanceSquared = std::numeric_limits<double>::infinity()) noexcept {
    if (maxChunks == 0) return std::unexpected(NearestReplayFailure::InvalidCapacity);
    if (hysteresisPercent > kMaxNearestReplayHysteresisPercent)
        return std::unexpected(NearestReplayFailure::InvalidHysteresis);
    if (std::isnan(maxDistanceSquared) || maxDistanceSquared < 0)
        return std::unexpected(NearestReplayFailure::InvalidRadius);
    for (const auto& candidate : candidates) {
        if (candidate.resident &&
            (!std::isfinite(candidate.distanceSquared) || candidate.distanceSquared < 0))
            return std::unexpected(NearestReplayFailure::InvalidDistance);
    }
    if (selectedIndices.size() < std::min(maxChunks, candidates.size()))
        return std::unexpected(NearestReplayFailure::InsufficientOutput);

    NearestReplayPlan plan{};
    bool havePrevious = false;
    std::size_t previousIndex = 0;
    const double scale = (100.0 - hysteresisPercent) / 100.0;
    const double weight = scale * scale;
    const auto before = [&](std::size_t a, std::size_t b) noexcept {
        const auto& left = candidates[a];
        const auto& right = candidates[b];
        const double leftPriority = left.distanceSquared * (left.active ? weight : 1.0);
        const double rightPriority = right.distanceSquared * (right.active ? weight : 1.0);
        if (leftPriority != rightPriority) return leftPriority < rightPriority;
        if (hysteresisPercent != 0 && left.active != right.active) return left.active;
        return a < b;
    };
    while (plan.selectedCount < maxChunks) {
        std::size_t nearest = candidates.size();
        mgfx::scene::SceneReplayCost nearestTotal{};
        for (std::size_t i = 0; i < candidates.size(); ++i) {
            const auto& candidate = candidates[i];
            if (!candidate.resident || candidate.distanceSquared > maxDistanceSquared) continue;
            if (havePrevious && !before(previousIndex, i)) continue;
            if (nearest != candidates.size() && !before(i, nearest)) continue;
            // Budgets only shrink: a rejected chunk cannot fit after another
            // selection. Skip it here instead of spending a scan advancing past it.
            const auto total = tryAdmitReplayCost(plan.total, candidate.cost, limits);
            if (!total) continue;
            nearest = i;
            nearestTotal = *total;
        }
        if (nearest == candidates.size()) break;
        previousIndex = nearest;
        havePrevious = true;
        selectedIndices[plan.selectedCount++] = nearest;
        plan.total = nearestTotal;
    }
    return plan;
}

} // namespace streaming_showcase
