#pragma once

// Showcase launch intent only. Kept independent of GLFW/Engine so the exact
// native entry-point parser can be exercised without constructing a renderer.
#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "InspectionViewControl.h"
#include "PulsePathControl.h"
#include "mgfx/procedural2B/core/Proc2BTypes.h"

namespace mgfx::proc2b_showcase {

struct ShowcaseCli {
    std::string world = "zen";
    // Pattern study name; empty when a world is shown.
    // empty when a world is shown.
    std::string pattern;
    std::string realization = "triptych";
    bool realizationSpecified = false;
    bool worldSpecified = false;
    bool studyIncompatibleOption = false;
    mgfx::procedural2B::PerformanceTier tier = mgfx::procedural2B::PerformanceTier::High;
    float density = 1.0f;
    std::uint64_t seed = 0x2B00D0102026ull;
    std::uint32_t candidates = 1u;
    bool openPortal = false;
    int maxFrames = 0; // 0 = interactive until window closed
    bool headlessCompileOnly = false;
    bool modern = false;
    bool animate = true;
    bool breathing = true;
    bool pulse = true;
    PulsePathControl::Path pulsePath = PulsePathControl::Path::Loop;
    bool pulsePathSpecified = false;
    InspectionViewControl::View view = InspectionViewControl::View::Orbit;
    bool viewSpecified = false;
    std::string soloDomain = "all";
    bool soloSpecified = false;
    std::string tourOutput;
    std::string captureOutput;
    unsigned tourSettleFrames = 12;
    bool tourSettleSpecified = false;
    bool starfield = true;
    float intensity = 1.0f;
    float speed = 1.0f;
    float wind = 0.25f;
    float warmth = 0.5f;
    float organicCurvature = 0.5f;
    float symmetry = 0.5f;
    float patina = 0.5f;
    float emissiveActivity = 0.5f;
    std::uint32_t morphologyComplexity = 1u;
    std::optional<float> botany;
    std::optional<float> circuit;
    std::optional<float> floorY;
    std::optional<float> centerZ;
    bool invalidModernInput = false;

    [[nodiscard]] bool patternStudy() const noexcept { return !pattern.empty(); }
};

inline constexpr std::array<std::string_view, 9> kShowcasePatternStudies{
    "enso", "sand", "lotus", "lattice", "harmonograph", "river", "mineral", "flow-realizations", "gyroid-rosette"};

inline void validateShowcaseLaunch(const ShowcaseCli& cli) {
    if ((cli.world == "room04b2" || cli.world == "mineral-river") && !cli.modern)
        throw std::invalid_argument("the mineral river sanctuary requires --modern");
    if (cli.patternStudy() && !cli.modern)
        throw std::invalid_argument("--pattern requires --modern");
    if (cli.patternStudy() && (cli.worldSpecified || cli.studyIncompatibleOption || !cli.tourOutput.empty()))
        throw std::invalid_argument("--pattern cannot be combined with a world, tour, world controls or animation controls");
    if (cli.realizationSpecified && cli.pattern != "flow-realizations")
        throw std::invalid_argument("--realization requires --pattern=flow-realizations");
    if (cli.realization != "triptych" && cli.realization != "texture" &&
        cli.realization != "relief" && cli.realization != "tube")
        throw std::invalid_argument("invalid flow realization");
    if (!cli.captureOutput.empty() && (cli.pattern != "flow-realizations" || !cli.modern ||
            cli.headlessCompileOnly || !cli.tourOutput.empty() || cli.soloSpecified ||
            (cli.viewSpecified && cli.view != InspectionViewControl::View::Front)))
        throw std::invalid_argument("--capture-out requires rendered flow-realizations, all domains and the front view");
    if (cli.pulsePathSpecified && !cli.modern)
        throw std::invalid_argument("--pulsepath requires --modern");
    if (cli.viewSpecified && !cli.modern)
        throw std::invalid_argument("--view requires --modern");
    if (cli.soloSpecified && (!cli.modern || cli.headlessCompileOnly || !cli.tourOutput.empty()))
        throw std::invalid_argument("--solo requires rendered --modern execution without --tour-out");
    if (!cli.tourOutput.empty() && (!cli.modern || cli.headlessCompileOnly || cli.viewSpecified))
        throw std::invalid_argument("--tour-out requires --modern, rendered execution and no --view");
    if (cli.tourSettleSpecified && cli.tourOutput.empty())
        throw std::invalid_argument("--tour-settle requires --tour-out");
    if (cli.modern && (cli.invalidModernInput || !std::isfinite(cli.density) ||
                      cli.density < 0.0f || cli.density > 2.0f || cli.candidates != 1))
        throw std::invalid_argument("modern showcase requires valid inputs, density in [0,2] and one candidate");
}

inline ShowcaseCli parseCli(int argc, char** argv) {
    ShowcaseCli cli{};
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        // Remember explicit options independently of ordering; defaults must
        // continue to work for every pre-existing world and for this study.
        constexpr std::array studyIncompatiblePrefixes{
            std::string_view{"--density="}, std::string_view{"--botany="},
            std::string_view{"--circuit="}, std::string_view{"--portal="},
            std::string_view{"--starfield="}, std::string_view{"--warmth="},
            std::string_view{"--curvature="}, std::string_view{"--symmetry="},
            std::string_view{"--patina="}, std::string_view{"--emission="},
            std::string_view{"--morphology="}, std::string_view{"--animate="},
            std::string_view{"--intensity="}, std::string_view{"--speed="},
            std::string_view{"--wind="}, std::string_view{"--breathing="},
            std::string_view{"--pulse="}, std::string_view{"--pulsepath="}};
        if (arg == "--open-portal" || arg == "--pulsepath" ||
            std::any_of(studyIncompatiblePrefixes.begin(), studyIncompatiblePrefixes.end(),
                        [arg](std::string_view prefix) { return arg.starts_with(prefix); }))
            cli.studyIncompatibleOption = true;
        if (arg == "--pattern" || arg.starts_with("--pattern=")) {
            const auto name = arg.substr(arg == "--pattern" ? arg.size() : 10);
            if (cli.patternStudy()) throw std::invalid_argument("--pattern may be specified only once");
            if (std::find(kShowcasePatternStudies.begin(), kShowcasePatternStudies.end(), name) ==
                kShowcasePatternStudies.end())
                throw std::invalid_argument("--pattern requires enso, sand, lotus, lattice, harmonograph, river, mineral, flow-realizations or gyroid-rosette");
            cli.pattern = std::string(name);
        } else if (arg == "--realization" || arg.starts_with("--realization=")) {
            const auto value = arg.substr(arg == "--realization" ? arg.size() : 14);
            if (cli.realizationSpecified || (value != "triptych" && value != "texture" &&
                    value != "relief" && value != "tube"))
                throw std::invalid_argument("--realization requires one of triptych, texture, relief or tube");
            cli.realization = std::string(value);
            cli.realizationSpecified = true;
        } else if (arg.starts_with("--world=")) {
            cli.worldSpecified = true;
            cli.world = std::string(arg.substr(8));
        } else if (arg.starts_with("--tier=")) {
            const auto v = arg.substr(7);
            if (v == "med") cli.tier = mgfx::procedural2B::PerformanceTier::Med;
            else if (v == "low") cli.tier = mgfx::procedural2B::PerformanceTier::Low;
            else { cli.tier = mgfx::procedural2B::PerformanceTier::High; if (v != "high") cli.invalidModernInput = true; }
        } else if (arg.starts_with("--density=")) {
            const std::string value(arg.substr(10)); char* end = nullptr;
            cli.density = std::strtof(value.c_str(), &end);
            if (end == value.c_str() || *end != '\0') cli.invalidModernInput = true;
        } else if (arg.starts_with("--seed=")) {
            const std::string value(arg.substr(7)); char* end = nullptr; errno = 0;
            cli.seed = std::strtoull(value.c_str(), &end, 0);
            if (end == value.c_str() || *end != '\0' || value.starts_with('-') || errno == ERANGE) cli.invalidModernInput = true;
        } else if (arg.starts_with("--candidates=")) {
            cli.candidates = std::clamp<std::uint32_t>(
                static_cast<std::uint32_t>(std::strtoul(std::string(arg.substr(13)).c_str(), nullptr, 10)), 1u, 8u);
            const auto value = arg.substr(13);
            std::uint32_t parsed = 0;
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
            if (error != std::errc{} || end != value.data() + value.size() || parsed != 1u)
                cli.invalidModernInput = true;
        } else if (arg == "--portal=open" || arg == "--open-portal") {
            cli.openPortal = true;
        } else if (arg == "--portal=closed") {
            cli.openPortal = false;
        } else if (arg == "--max-frames" || arg.starts_with("--max-frames=")) {
            // Zero means an intentionally interactive run. A typo must never
            // silently become zero (or overflow) and start unbounded native work.
            const auto value = arg.substr(arg == "--max-frames" ? arg.size() : 13);
            int frames = 0;
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), frames);
            if (value.empty() || value.front() == '-' || error != std::errc{} ||
                end != value.data() + value.size())
                throw std::invalid_argument("--max-frames requires an integer in [0, INT_MAX]; 0 is interactive");
            cli.maxFrames = frames;
        } else if (arg == "--compile-only") {
            cli.headlessCompileOnly = true;
        } else if (arg == "--solo" || arg.starts_with("--solo=")) {
            const auto value = arg.substr(arg == "--solo" ? arg.size() : 7);
            if (cli.soloSpecified || value.empty() || value.size() > 64 ||
                !std::all_of(value.begin(), value.end(), [](char c) {
                    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
                }))
                throw std::invalid_argument("--solo requires one domain ID (lowercase letters, digits or hyphens)");
            cli.soloDomain = std::string(value);
            cli.soloSpecified = true;
        } else if (arg == "--capture-out" || arg.starts_with("--capture-out=")) {
            const auto value = arg.substr(arg == "--capture-out" ? arg.size() : 14);
            if (value.empty() || !cli.captureOutput.empty() || value.find_first_of("\t\r\n") != std::string_view::npos)
                throw std::invalid_argument("--capture-out requires one nonempty output path");
            cli.captureOutput = std::string(value);
        } else if (arg == "--tour-out" || arg.starts_with("--tour-out=")) {
            const auto value = arg.substr(arg == "--tour-out" ? arg.size() : 11);
            if (value.empty() || !cli.tourOutput.empty() || value.find_first_of("\t\r\n") != std::string_view::npos)
                throw std::invalid_argument("--tour-out requires one nonempty output path");
            cli.tourOutput = std::string(value);
        } else if (arg == "--tour-settle" || arg.starts_with("--tour-settle=")) {
            const auto value = arg.substr(arg == "--tour-settle" ? arg.size() : 14);
            unsigned frames = 0;
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), frames);
            if (cli.tourSettleSpecified || value.empty() || error != std::errc{} ||
                end != value.data() + value.size() || frames < 1 || frames > 120)
                throw std::invalid_argument("--tour-settle requires one integer in [1,120]");
            cli.tourSettleFrames = frames;
            cli.tourSettleSpecified = true;
        } else if (arg == "--modern") {
            cli.modern = true;
        } else if (PulsePathControl::isOption(arg)) {
            cli.pulsePathSpecified = true;
            const auto path = PulsePathControl::parseOption(arg);
            if (path) cli.pulsePath = *path;
            else cli.invalidModernInput = true;
        } else if (InspectionViewControl::isOption(arg)) {
            const auto view = InspectionViewControl::parseOption(arg);
            if (view && !cli.viewSpecified) cli.view = *view;
            else cli.invalidModernInput = true;
            cli.viewSpecified = true;
        } else if (arg == "--animate=on" || arg == "--animate=1" || arg == "--animate=true") {
            cli.animate = true;
        } else if (arg == "--animate=off" || arg == "--animate=0" || arg == "--animate=false") {
            cli.animate = false;
        } else if (arg.starts_with("--breathing=") || arg.starts_with("--pulse=") || arg.starts_with("--starfield=")) {
            const auto equal = arg.find('=');
            const auto name = arg.substr(0, equal), value = arg.substr(equal + 1);
            const bool on = value == "1" || value == "on" || value == "true";
            if (!on && value != "0" && value != "off" && value != "false") cli.invalidModernInput = true;
            if (name == "--breathing") cli.breathing = on;
            else if (name == "--pulse") cli.pulse = on;
            else cli.starfield = on;
        } else if (arg.starts_with("--morphology=")) {
            const auto value = arg.substr(13);
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), cli.morphologyComplexity);
            if (error != std::errc{} || end != value.data() + value.size() || cli.morphologyComplexity > 2u)
                cli.invalidModernInput = true;
        } else if (arg.starts_with("--warmth=") || arg.starts_with("--curvature=") ||
                   arg.starts_with("--symmetry=") || arg.starts_with("--patina=") ||
                   arg.starts_with("--emission=") || arg.starts_with("--wind=") || arg.starts_with("--botany=") ||
                   arg.starts_with("--circuit=") || arg.starts_with("--floor-y=") ||
                   arg.starts_with("--center-z=")) {
            const auto equal = arg.find('=');
            const auto name = arg.substr(0, equal);
            const std::string value(arg.substr(equal + 1)); char* end = nullptr;
            const float parsed = std::strtof(value.c_str(), &end);
            const bool coordinate = name == "--floor-y" || name == "--center-z";
            if (end == value.c_str() || *end != '\0' || !std::isfinite(parsed) ||
                (coordinate ? std::abs(parsed) >= 1000.0f : parsed < 0.0f || parsed > 1.0f))
                cli.invalidModernInput = true;
            if (name == "--warmth") cli.warmth = parsed;
            else if (name == "--curvature") cli.organicCurvature = parsed;
            else if (name == "--symmetry") cli.symmetry = parsed;
            else if (name == "--patina") cli.patina = parsed;
            else if (name == "--emission") cli.emissiveActivity = parsed;
            else if (name == "--wind") cli.wind = parsed;
            else if (name == "--botany") cli.botany = parsed;
            else if (name == "--circuit") cli.circuit = parsed;
            else if (name == "--floor-y") cli.floorY = parsed;
            else cli.centerZ = parsed;
        } else if (arg.starts_with("--intensity=") || arg.starts_with("--speed=")) {
            const bool intensity = arg.starts_with("--intensity=");
            const std::string value(arg.substr(intensity ? 12 : 8)); char* end = nullptr;
            const float parsed = std::strtof(value.c_str(), &end);
            if (end == value.c_str() || *end != '\0' || !std::isfinite(parsed) || parsed < 0.0f || parsed > 2.0f)
                cli.invalidModernInput = true;
            if (intensity) cli.intensity = parsed; else cli.speed = parsed;
        } else if (arg.starts_with("--animate=")) {
            cli.invalidModernInput = true;
        } else {
            cli.invalidModernInput = true;
        }
    }
    validateShowcaseLaunch(cli);
    // A minimized or unavailable presentation must not leave an automated tour
    // interactive forever. This is an attempt cap, not proof of visible output.
    if ((!cli.tourOutput.empty() || !cli.captureOutput.empty()) && cli.maxFrames == 0) cli.maxFrames = 600;
    return cli;
}

} // namespace mgfx::proc2b_showcase
