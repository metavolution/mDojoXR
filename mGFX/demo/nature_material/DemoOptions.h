#pragma once

#include "MaterialAuthoring.h"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <system_error>

namespace material_authoring {

struct DemoOptions {
    double seconds = 0.0;
    double bakeHz = 15.0;
    double submitHz = 0.0;
    bool live = true;
    BakeOptions bake{};
    SamplerOptions sampler{};
};

namespace detail {
[[noreturn]] inline void demoUsage() {
    throw std::runtime_error("usage: mgfx_demo_nature_material [--seconds N] [--bake-hz N] [--submit-hz N] [--bake-extent 512|1024] [--bake-budget-mib N] [--wear | --transition | --sequence | --eased-sequence | --smoother-sequence | --wet-cycle | --wet-response | --wet-response-curved | --wet-band U,W,D (repeat up to 8 times) | --morph-seconds N | --distance-sequence N | --pingpong-distance N] [--cycle-seconds N] [--reverse-sequence | --pingpong-sequence] [--static] (0 < rates <= 240; bake budget is positive MiB for four outputs and one scratch payload, excluding allocation overhead; 1024 requires a larger explicit budget; cycle options require a looping sequence or wet cycle; pingpong uses a full out-and-back period)");
}

inline std::string_view demoNextArgument(int& i, int argc, char* const* argv) {
    if (i + 1 >= argc) demoUsage();
    return argv[++i];
}

inline double demoPositiveReal(std::string_view value) {
    double number = 0.0;
    const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), number);
    if (ec != std::errc{} || end != value.data() + value.size() ||
        !std::isfinite(number) || number <= 0.0) demoUsage();
    return number;
}
} // namespace detail

// Cold CPU boundary: retain values, never borrowed argument strings. Native
// setup can consume the returned configuration without repeating CLI policy.
inline DemoOptions parseDemoOptions(int argc, char* const* argv) {
    DemoOptions options{};
    auto& sampler = options.sampler;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--static") { options.live = false; continue; }
        if (arg == "--wear") { sampler.wear = true; continue; }
        if (arg == "--transition") { sampler.transition = true; continue; }
        if (arg == "--sequence") { sampler.sequence = true; continue; }
        if (arg == "--eased-sequence") { sampler.easedSequence = true; continue; }
        if (arg == "--smoother-sequence") { sampler.smootherSequence = true; continue; }
        if (arg == "--wet-cycle") { sampler.wetCycle = true; continue; }
        if (arg == "--reverse-sequence") {
            if (sampler.cyclePlayback == CyclePlayback::PingPong)
                throw std::invalid_argument("--reverse-sequence and --pingpong-sequence are mutually exclusive");
            sampler.cyclePlayback = CyclePlayback::Reverse;
            continue;
        }
        if (arg == "--pingpong-sequence") {
            if (sampler.cyclePlayback == CyclePlayback::Reverse)
                throw std::invalid_argument("--reverse-sequence and --pingpong-sequence are mutually exclusive");
            sampler.cyclePlayback = CyclePlayback::PingPong;
            continue;
        }
        if (arg == "--wet-response") {
            // Curved mode takes precedence regardless of argument order.
            if (sampler.wetnessResponse == WetnessResponseMode::None)
                sampler.wetnessResponse = WetnessResponseMode::Constant;
            continue;
        }
        if (arg == "--wet-response-curved") {
            sampler.wetnessResponse = WetnessResponseMode::Curved;
            continue;
        }
        if (arg == "--wet-band") {
            sampler.wetnessBands.append(detail::demoNextArgument(i, argc, argv));
            sampler.wetnessResponse = WetnessResponseMode::Curved;
            continue;
        }
        if (arg == "--bake-extent") {
            const auto value = detail::demoNextArgument(i, argc, argv);
            const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), options.bake.extent);
            if (ec != std::errc{} || end != value.data() + value.size()) detail::demoUsage();
            continue;
        }
        if (arg == "--bake-budget-mib") {
            const auto value = detail::demoNextArgument(i, argc, argv);
            std::uint64_t mib = 0;
            const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), mib);
            constexpr std::uint64_t kBytesPerMiB = 1024ull * 1024;
            if (ec != std::errc{} || end != value.data() + value.size() || mib == 0 ||
                mib > std::numeric_limits<std::uint64_t>::max() / kBytesPerMiB) detail::demoUsage();
            options.bake.maxPayloadBytes = mib * kBytesPerMiB;
            continue;
        }
        if (arg == "--seconds") {
            options.seconds = detail::demoPositiveReal(detail::demoNextArgument(i, argc, argv));
            continue;
        }
        if (arg == "--bake-hz" || arg == "--submit-hz") {
            const double value = detail::demoPositiveReal(detail::demoNextArgument(i, argc, argv));
            if (value > 240.0) detail::demoUsage();
            if (arg == "--bake-hz") options.bakeHz = value;
            else options.submitHz = value;
            continue;
        }
        if (arg == "--distance-sequence") {
            sampler.distanceSequenceMeters = detail::demoPositiveReal(detail::demoNextArgument(i, argc, argv));
            continue;
        }
        if (arg == "--pingpong-distance") {
            sampler.pingPongDistanceMeters = detail::demoPositiveReal(detail::demoNextArgument(i, argc, argv));
            continue;
        }
        if (arg == "--morph-seconds") {
            sampler.morphSeconds = detail::demoPositiveReal(detail::demoNextArgument(i, argc, argv));
            continue;
        }
        if (arg == "--cycle-seconds") {
            sampler.cycleSeconds = detail::demoPositiveReal(detail::demoNextArgument(i, argc, argv));
            continue;
        }
        detail::demoUsage();
    }
    options.bake.validate();
    options.sampler.validate();
    return options;
}
} // namespace material_authoring
