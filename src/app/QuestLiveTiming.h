#pragma once

#include <chrono>
#include <cstdint>
#include <optional>

namespace mdojo {

// Monotonic observation clock, independent of simulation and OpenXR XrTime.
// Its epoch is set only by a successfully submitted live projection.
struct QuestLiveTiming {
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    std::optional<TimePoint> epoch;
    std::uint32_t firstProjectionStep = 0;
    std::uint32_t captureStep = 0;
    double captureElapsedSeconds = -1.0;
    double captureSourceSeconds = -1.0;
    double endElapsedSeconds = -1.0;
    bool captureProjectionSubmitted = false;

    [[nodiscard]] double elapsed(TimePoint now) const noexcept {
        return epoch ? std::chrono::duration<double>(now - *epoch).count() : -1.0;
    }
    void observeProjection(std::uint32_t step, TimePoint now) noexcept {
        if (!epoch && step != 0) { epoch = now; firstProjectionStep = step; }
    }
    [[nodiscard]] bool selectCapture(std::uint32_t step, TimePoint now,
                                     unsigned captureAfter, unsigned duration,
                                     double sourceSeconds) noexcept {
        const double age = elapsed(now);
        if (!epoch || captureStep || !step || !captureAfter ||
            age < captureAfter || age >= duration) return false;
        captureStep = step;
        captureElapsedSeconds = age;
        captureSourceSeconds = sourceSeconds;
        return true;
    }
};

} // namespace mdojo
