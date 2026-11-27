#pragma once

#include <charconv>
#include <cmath>
#include <cstddef>
#include <expected>
#include <limits>
#include <optional>
#include <string_view>
#include <system_error>

#include "NearestPreparation.h"
#include "NearestReplay.h"
#include "ReplayWindow.h"

namespace streaming_showcase {

struct StreamingOptions {
    std::size_t replayWindowCapacity = 0;
    std::size_t nearestReplayCapacity = 0;
    unsigned nearestReplayHysteresisPercent = 0;
    bool releaseDormant = false;
    double nearestReplayRadiusSquared = std::numeric_limits<double>::infinity();
    bool prepareNearest = false;
    double preparationLookaheadSeconds = 0;
    bool replayBounds = false;
    // Parsing inherits the final replay radius unless an override is supplied.
    double nearestPreparationRadiusSquared = std::numeric_limits<double>::infinity();
};

[[nodiscard]] inline std::optional<double> parseStreamingRadiusSquared(std::string_view value) noexcept {
    double radius = 0.0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), radius);
    const double squared = radius * radius;
    if (error != std::errc{} || end != value.data() + value.size() ||
        !std::isfinite(radius) || radius <= 0.0 || !std::isfinite(squared) || squared == 0.0)
        return std::nullopt;
    return squared;
}

// Unknown options remain available to the sample's render-quality parser.
// Parsing does not access renderer state or allocate memory.
[[nodiscard]] inline std::expected<StreamingOptions, const char*>
parseStreamingOptions(int argc, const char* const* argv, std::size_t chunkCount) noexcept {
    if (argc < 0 || (argc > 0 && !argv))
        return std::unexpected("invalid argument list");

    StreamingOptions options{};
    bool seenHysteresis = false;
    bool seenRadius = false;
    bool seenPreparationRadius = false;
    bool seenPreparationLookahead = false;
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) return std::unexpected("invalid argument list");
        const std::string_view argument(argv[i]);
        if (argument == "--") break;
        if (argument == "--release-dormant") {
            if (options.releaseDormant) return std::unexpected("duplicate --release-dormant");
            options.releaseDormant = true;
            continue;
        }
        if (argument == "--prepare-nearest") {
            if (options.prepareNearest) return std::unexpected("duplicate --prepare-nearest");
            options.prepareNearest = true;
            continue;
        }
        if (argument.starts_with("--prepare-nearest="))
            return std::unexpected("--prepare-nearest does not take a value");
        if (argument == "--replay-bounds") {
            if (options.replayBounds) return std::unexpected("duplicate --replay-bounds");
            options.replayBounds = true;
            continue;
        }
        if (argument.starts_with("--replay-bounds="))
            return std::unexpected("--replay-bounds does not take a value");
        if (argument == "--replay-window")
            return std::unexpected("use --replay-window=N");
        if (argument == "--replay-nearest")
            return std::unexpected("use --replay-nearest=N");
        if (argument == "--replay-hysteresis")
            return std::unexpected("use --replay-hysteresis=P");
        if (argument == "--replay-radius")
            return std::unexpected("use --replay-radius=R");
        if (argument == "--prepare-radius")
            return std::unexpected("use --prepare-radius=R");
        if (argument == "--prepare-lookahead")
            return std::unexpected("use --prepare-lookahead=S");
        constexpr std::string_view prefix = "--replay-window=";
        constexpr std::string_view nearestPrefix = "--replay-nearest=";
        constexpr std::string_view hysteresisPrefix = "--replay-hysteresis=";
        constexpr std::string_view radiusPrefix = "--replay-radius=";
        constexpr std::string_view preparationRadiusPrefix = "--prepare-radius=";
        constexpr std::string_view preparationLookaheadPrefix = "--prepare-lookahead=";
        if (argument.starts_with(prefix)) {
            const auto capacity = parseReplayWindowCapacity(argument.substr(prefix.size()));
            if (!capacity || *capacity > chunkCount || options.replayWindowCapacity != 0)
                return std::unexpected("--replay-window requires one value within the chunk count");
            options.replayWindowCapacity = *capacity;
        } else if (argument.starts_with(nearestPrefix)) {
            const auto capacity = parseReplayWindowCapacity(argument.substr(nearestPrefix.size()));
            if (!capacity || *capacity > chunkCount || options.nearestReplayCapacity != 0)
                return std::unexpected("--replay-nearest requires one value within the chunk count");
            options.nearestReplayCapacity = *capacity;
        } else if (argument.starts_with(hysteresisPrefix)) {
            const auto value = argument.substr(hysteresisPrefix.size());
            unsigned percent = 0;
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), percent);
            if (seenHysteresis || error != std::errc{} || end != value.data() + value.size() ||
                percent > kMaxNearestReplayHysteresisPercent)
                return std::unexpected("--replay-hysteresis requires one integer from 0 to 50");
            seenHysteresis = true;
            options.nearestReplayHysteresisPercent = percent;
        } else if (argument.starts_with(radiusPrefix)) {
            const auto squared = parseStreamingRadiusSquared(argument.substr(radiusPrefix.size()));
            if (seenRadius || !squared)
                return std::unexpected("--replay-radius requires one finite positive radius with a representable square");
            seenRadius = true;
            options.nearestReplayRadiusSquared = *squared;
        } else if (argument.starts_with(preparationRadiusPrefix)) {
            const auto squared = parseStreamingRadiusSquared(argument.substr(preparationRadiusPrefix.size()));
            if (seenPreparationRadius || !squared)
                return std::unexpected("--prepare-radius requires one finite positive radius with a representable square");
            seenPreparationRadius = true;
            options.nearestPreparationRadiusSquared = *squared;
        } else if (argument.starts_with(preparationLookaheadPrefix)) {
            const auto value = argument.substr(preparationLookaheadPrefix.size());
            double seconds = 0.0;
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), seconds);
            if (seenPreparationLookahead || error != std::errc{} || end != value.data() + value.size() ||
                !std::isfinite(seconds) || std::signbit(seconds) || seconds > kMaxPreparationLookaheadSeconds)
                return std::unexpected("--prepare-lookahead requires one finite value from 0 to 10 seconds");
            seenPreparationLookahead = true;
            options.preparationLookaheadSeconds = seconds;
        }
    }
    if (options.nearestReplayCapacity != 0 && options.replayWindowCapacity != 0)
        return std::unexpected("--replay-nearest and --replay-window are mutually exclusive");
    if (options.nearestReplayCapacity != 0 && options.releaseDormant)
        return std::unexpected("--replay-nearest is incompatible with --release-dormant");
    if (seenHysteresis && options.nearestReplayCapacity == 0)
        return std::unexpected("--replay-hysteresis requires --replay-nearest=N");
    if (seenRadius && options.nearestReplayCapacity == 0)
        return std::unexpected("--replay-radius requires --replay-nearest=N");
    if (options.prepareNearest && options.nearestReplayCapacity == 0)
        return std::unexpected("--prepare-nearest requires --replay-nearest=N");
    if (seenPreparationRadius && !options.prepareNearest)
        return std::unexpected("--prepare-radius requires --prepare-nearest");
    if (seenPreparationLookahead && !options.prepareNearest)
        return std::unexpected("--prepare-lookahead requires --prepare-nearest");
    if (options.replayBounds && options.nearestReplayCapacity == 0)
        return std::unexpected("--replay-bounds requires --replay-nearest=N");
    if (options.releaseDormant && options.replayWindowCapacity == 0)
        return std::unexpected("--release-dormant requires --replay-window=N");
    if (!seenPreparationRadius)
        options.nearestPreparationRadiusSquared = options.nearestReplayRadiusSquared;
    return options;
}

} // namespace streaming_showcase
