#pragma once

// Tiny real recordings shared by the source, pipeline and host contracts.
// Expected accepted instants are authored here, not calculated by replay policy.
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

#include "persistence/BinarySessionWriter.h"
#include "tracking/ReplayPlaybackFailure.h"

namespace replay_clock_fixture {

struct Case {
    const char* name;
    std::vector<double> sourceTimes;
    std::vector<double> acceptedTimes;
    mdojo::ReplayPlaybackFailure failure;
    std::size_t cursorAtFailure;
};

inline std::array<Case, 4> cases() {
    const double largest = std::numeric_limits<double>::max();
    const double quarter = largest / 4.0;
    return {{
        {"timeline-overflow", {-largest, largest}, {},
         mdojo::ReplayPlaybackFailure::TimelineUnrepresentable, 0},
        {"period-overflow", {0.0, largest}, {0.0, largest},
         mdojo::ReplayPlaybackFailure::LoopDurationUnrepresentable, 0},
        {"clock-overflow", {0.0, quarter},
         {0.0, quarter, 2.0 * quarter, 3.0 * quarter, largest},
         mdojo::ReplayPlaybackFailure::ClockOverflow, 1},
        {"clock-precision", {0.0, std::numeric_limits<double>::denorm_min(), 1.0},
         {0.0, std::numeric_limits<double>::denorm_min(), 1.0, 1.5},
         mdojo::ReplayPlaybackFailure::ClockPrecisionExhausted, 1},
    }};
}

inline std::string write(const std::filesystem::path& directory,
                         const std::vector<double>& sourceTimes) {
    mdojo::BinarySessionWriter writer;
    mdojo::BinarySessionWriter::Config config;
    config.outputDirectory = directory.string();
    config.maxFramesPerChunk = 2;
    if (!writer.beginSession(config)) return {};
    for (std::size_t i = 0; i < sourceTimes.size(); ++i) {
        mdojo::TrackingFrame frame{};
        frame.frameIndex = i;
        frame.appTimeSeconds = sourceTimes[i];
        frame.sourceTimestampNs = 1234 + static_cast<std::int64_t>(i);
        frame.sourceKind = static_cast<std::uint8_t>(mdojo::TrackingSourceKind::MockSaber);
        frame.headsetTracked = frame.rightControllerTracked = 1;
        frame.rightControllerPose.position[0] = static_cast<float>(i) + 0.25f;
        frame.rightControllerPose.position[1] = 1.25f;
        if (!writer.pushFrame(frame)) return {};
    }
    const std::string path = writer.filePath();
    return writer.endSession() ? path : std::string{};
}

inline std::string bytes(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

inline bool retainsSource(const mdojo::TrackingFrame& frame, std::size_t index,
                          double sourceTime) {
    return frame.frameIndex == index && frame.appTimeSeconds == sourceTime &&
        frame.sourceTimestampNs == 1234 + static_cast<std::int64_t>(index) &&
        frame.sourceKind == static_cast<std::uint8_t>(mdojo::TrackingSourceKind::MockSaber) &&
        frame.headsetTracked == 1 && frame.rightControllerTracked == 1 &&
        frame.rightControllerPose.position[0] == static_cast<float>(index) + 0.25f &&
        frame.rightControllerPose.position[1] == 1.25f;
}

}  // namespace replay_clock_fixture
