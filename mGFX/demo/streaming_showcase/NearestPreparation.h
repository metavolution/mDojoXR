#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <expected>
#include <limits>
#include <optional>
#include <span>

namespace streaming_showcase {

struct NearestPreparationCandidate {
    double distanceSquared = 0;
    bool waiting = false;
};

inline constexpr double kMaxPreparationLookaheadSeconds = 10.0;

enum class NearestPreparationFailure { InvalidRadius, InvalidDistance, InvalidLookahead, InvalidMotion };

[[nodiscard]] constexpr const char*
nearestPreparationFailureMessage(NearestPreparationFailure failure) noexcept {
    switch (failure) {
    case NearestPreparationFailure::InvalidRadius: return "preparation squared radius must be nonnegative and not NaN";
    case NearestPreparationFailure::InvalidDistance: return "waiting preparation distance must be finite and nonnegative";
    case NearestPreparationFailure::InvalidLookahead: return "preparation lookahead must be finite and between 0 and 10 seconds";
    case NearestPreparationFailure::InvalidMotion: return "preparation eye, velocity and predicted eye must be finite";
    }
    return "invalid nearest preparation failure";
}

// Predict preparation intent only; this is neither a visibility test nor a
// change to the eye used for resident replay or rendering. Zero lookahead
// preserves the finite input eye and does not require a valid unused velocity.
[[nodiscard]] inline std::expected<std::array<double, 3>, NearestPreparationFailure>
predictPreparationEye(std::array<double, 3> eye, std::array<double, 3> velocity,
                      double seconds) noexcept {
    if (!std::isfinite(seconds) || seconds < 0.0 || seconds > kMaxPreparationLookaheadSeconds)
        return std::unexpected(NearestPreparationFailure::InvalidLookahead);
    for (double component : eye) {
        if (!std::isfinite(component)) return std::unexpected(NearestPreparationFailure::InvalidMotion);
    }
    if (seconds == 0.0) return eye;
    for (std::size_t i = 0; i < eye.size(); ++i) {
        if (!std::isfinite(velocity[i])) return std::unexpected(NearestPreparationFailure::InvalidMotion);
        eye[i] = std::fma(velocity[i], seconds, eye[i]);
        if (!std::isfinite(eye[i])) return std::unexpected(NearestPreparationFailure::InvalidMotion);
    }
    return eye;
}

// Distances describe chunk origins, not geometry bounds or frustum visibility.
// Validate every waiting candidate, including those outside the radius. Ties
// preserve inventory order; a disengaged result means no candidate is eligible.
[[nodiscard]] inline std::expected<std::optional<std::size_t>, NearestPreparationFailure>
selectNearestPreparation(
    std::span<const NearestPreparationCandidate> candidates,
    double maxDistanceSquared = std::numeric_limits<double>::infinity()) noexcept {
    if (std::isnan(maxDistanceSquared) || maxDistanceSquared < 0)
        return std::unexpected(NearestPreparationFailure::InvalidRadius);
    std::optional<std::size_t> nearest;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const auto& candidate = candidates[i];
        if (!candidate.waiting) continue;
        if (!std::isfinite(candidate.distanceSquared) || candidate.distanceSquared < 0)
            return std::unexpected(NearestPreparationFailure::InvalidDistance);
        if (candidate.distanceSquared > maxDistanceSquared) continue;
        if (!nearest || candidate.distanceSquared < candidates[*nearest].distanceSquared)
            nearest = i;
    }
    return nearest;
}

} // namespace streaming_showcase
