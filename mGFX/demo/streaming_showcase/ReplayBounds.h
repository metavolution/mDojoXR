#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <expected>

namespace streaming_showcase {

struct ReplayBounds {
    std::array<double, 3> minimum{}, maximum{};
};

enum class ReplayBoundsFailure { InvalidBounds, InvalidEye, UnrepresentableDistance };

[[nodiscard]] inline std::expected<double, ReplayBoundsFailure> squaredDistanceToReplayBounds(
    const ReplayBounds& bounds, const std::array<double, 3>& eye) noexcept {
    for (std::size_t axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(bounds.minimum[axis]) || !std::isfinite(bounds.maximum[axis]) ||
            bounds.minimum[axis] > bounds.maximum[axis]) {
            return std::unexpected(ReplayBoundsFailure::InvalidBounds);
        }
    }
    for (double coordinate : eye) {
        if (!std::isfinite(coordinate)) return std::unexpected(ReplayBoundsFailure::InvalidEye);
    }
    double squared = 0.0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        double delta = 0.0;
        if (eye[axis] < bounds.minimum[axis]) delta = bounds.minimum[axis] - eye[axis];
        else if (eye[axis] > bounds.maximum[axis]) delta = eye[axis] - bounds.maximum[axis];
        squared += delta * delta;
        if (!std::isfinite(squared)) return std::unexpected(ReplayBoundsFailure::UnrepresentableDistance);
    }
    return squared;
}

} // namespace streaming_showcase
