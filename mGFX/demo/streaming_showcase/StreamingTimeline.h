#pragma once

#include <chrono>

namespace streaming_showcase {

// Tracks elapsed time and dispatch deadlines; the caller owns admission.
class StreamingTimeline {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    explicit StreamingTimeline(TimePoint start) noexcept
        : start_(start), nextDispatch_(start + std::chrono::seconds(1)) {}

    [[nodiscard]] double elapsedSeconds(TimePoint now) const noexcept {
        return std::chrono::duration<double>(now - start_).count();
    }

    [[nodiscard]] bool dispatchDue(TimePoint now) const noexcept {
        return now >= nextDispatch_;
    }

    void didDispatch(TimePoint now) noexcept {
        nextDispatch_ = now + std::chrono::seconds(2);
    }

private:
    TimePoint start_;
    TimePoint nextDispatch_;
};

} // namespace streaming_showcase
