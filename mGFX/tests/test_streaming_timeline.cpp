#include "../demo/streaming_showcase/StreamingTimeline.h"

#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using streaming_showcase::StreamingTimeline;
using namespace std::chrono_literals;

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void deadlineAndCommit() {
    const StreamingTimeline::TimePoint start{};
    StreamingTimeline timeline(start);
    require(!timeline.dispatchDue(start + 999ms), "first dispatch became due early");
    require(timeline.dispatchDue(start + 1s), "first dispatch not due at one second");
    require(timeline.dispatchDue(start + 1s), "polling consumed the due deadline");
    require(timeline.dispatchDue(start + 1500ms), "uncommitted deadline did not remain due");
    timeline.didDispatch(start + 1500ms);
    require(!timeline.dispatchDue(start + 3499ms), "committed dispatch deadline became due early");
    require(timeline.dispatchDue(start + 3500ms), "committed dispatch deadline is not two seconds later");

    // A blocked load or delayed poll schedules from the eventual dispatch,
    // without replaying deadlines that elapsed during the delay.
    require(timeline.dispatchDue(start + 12s), "delayed dispatch was not due");
    timeline.didDispatch(start + 12s);
    require(!timeline.dispatchDue(start + 12s), "delayed dispatch allowed an immediate catch-up");
    require(!timeline.dispatchDue(start + 13999ms), "delayed dispatch deadline became due early");
    require(timeline.dispatchDue(start + 14s), "delayed dispatch did not reset from actual time");
}

void frameRates() {
    constexpr std::array rates{30, 60, 144, 240};
    constexpr std::array expected{1, 3, 5, 7};
    const StreamingTimeline::TimePoint start{};
    for (int rate : rates) {
        StreamingTimeline timeline(start);
        std::size_t dispatched = 0;
        for (int frame = 0; frame <= rate * 7; ++frame) {
            const auto elapsed = std::chrono::duration_cast<StreamingTimeline::Clock::duration>(
                std::chrono::duration<double>(static_cast<double>(frame) / rate));
            const auto now = start + elapsed;
            if (!timeline.dispatchDue(now)) continue;
            require(dispatched < expected.size(), "unexpected extra frame-rate dispatch");
            require(now == start + std::chrono::seconds(expected[dispatched]),
                    "dispatch depended on simulated frame rate");
            ++dispatched;
            timeline.didDispatch(now);
        }
        require(dispatched == expected.size(), "missing frame-rate dispatch");
    }
}

void elapsed() {
    const StreamingTimeline::TimePoint origin{};
    const auto start = origin + 42s;
    StreamingTimeline timeline(start);
    require(timeline.elapsedSeconds(start) == 0.0, "elapsed time did not start at zero");
    require(std::abs(timeline.elapsedSeconds(start + 1250ms) - 1.25) < 1e-12,
            "fractional elapsed time is incorrect");
    require(std::abs(timeline.elapsedSeconds(start + 100h + 125ms) - 360000.125) < 1e-9,
            "large elapsed time is incorrect");
    timeline.didDispatch(start + 8s);
    require(std::abs(timeline.elapsedSeconds(start + 9250ms) - 9.25) < 1e-12,
            "dispatch changed the elapsed-time origin");
}
} // namespace

int main() {
    try {
        deadlineAndCommit();
        frameRates();
        elapsed();
        std::cout << "streaming timeline: deadlines, dispatch reset, frame rates and elapsed time passed\n";
    } catch (const std::exception& error) {
        std::cerr << "streaming timeline: " << error.what() << '\n';
        return 1;
    }
}
