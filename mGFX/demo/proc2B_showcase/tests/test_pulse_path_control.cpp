#include <cmath>
#include <iostream>
#include <string_view>
#include <utility>

#include "../PulsePathControl.h"

namespace {
using mgfx::proc2b_showcase::PulsePathControl;
using mgfx::procedural2B::LivingAnimationMode;
using mgfx::procedural2B::LivingPhaseChannel;
using mgfx::procedural2B::surfaces::evaluateLivingPresentation;
using Path = PulsePathControl::Path;
int checks = 0;
int failures = 0;

void require(bool condition, const char* message) {
    ++checks;
    if (!condition) { ++failures; std::cerr << "[FAIL] " << message << '\n'; }
}

void testSelectionAndKeyEdges() {
    for (const auto& [value, expected] : {std::pair{"loop", Path::Loop},
                                       std::pair{"pingpong", Path::PingPong}}) {
        const auto parsed = PulsePathControl::parseValue(value);
        require(parsed && *parsed == expected, "CLI path value must select the requested motion");
        const auto option = std::string(PulsePathControl::kOption) + value;
        require(PulsePathControl::isOption(option) && PulsePathControl::parseOption(option) == parsed,
                "the host's complete CLI option must decode to the same selected path");
        if (!parsed) continue;
        PulsePathControl control(*parsed);
        require(std::string_view(control.label()) == value, "status label must identify the active path");
        require(!control.updateToggle(false) && control.path() == expected,
                "released key must preserve the selected initial path");
        require(control.updateToggle(true) && control.path() != expected,
                "first press must change the resident path");
        for (unsigned heldFrames = 0; heldFrames < 120; ++heldFrames)
            require(!control.updateToggle(true) && control.path() != expected,
                    "holding P must not retrigger at rendering cadence");
        require(!control.updateToggle(false), "release must not change the path");
        require(control.updateToggle(true) && control.path() == expected,
                "release followed by a new press must toggle back");
    }
    for (std::string_view invalid : {"", "PingPong", "pingpong ", "unknown", "1", "loop&speed=2"})
        require(!PulsePathControl::parseValue(invalid), "malformed path values must reject");
    require(PulsePathControl::isOption("--pulsepath") && !PulsePathControl::parseOption("--pulsepath"),
            "bare path option must be recognized as an invalid request, not ignored by legacy mode");
    for (std::string_view invalid : {"--pulsepath=", "--pulsepath=unknown", "--pulsepath=PingPong", "--speed=1"})
        require(!PulsePathControl::parseOption(invalid), "invalid complete options must not select a path");
    require(!PulsePathControl::isOption("--speed=1") && !PulsePathControl::isOption("--pulsepathology=loop"),
            "path recognition must not consume unrelated options");
    PulsePathControl defaults;
    require(defaults.path() == Path::Loop && std::string_view(defaults.label()) == "loop",
            "omitting the option must retain existing loop presentation");
}

void testResidentEvaluatorSelection() {
    LivingPhaseChannel channel;
    channel.mode = LivingAnimationMode::ArcLengthPulse;
    channel.pulseAmplitude = 0.5f;
    channel.solitonSpeed = 1.0f;
    channel.solitonWidth = 0.125f;
    channel.phaseOffsetRadians = 0;
    PulsePathControl control;
    constexpr double rendererTime = 16777216.25;
    const auto evaluate = [&](bool enabled = true) {
        const mgfx::procedural2B::surfaces::LivingPresentationControls controls{
            .animate = enabled, .pulsePath = control.path()};
        return evaluateLivingPresentation(channel, rendererTime, controls);
    };
    const auto before = evaluate();
    require(before.arcLengthPulse && before.arcLengthPulse->wavePhase == 0.25f,
            "initial path must use the current precise renderer time");
    require(control.updateToggle(true), "P must select the returning path");
    const auto after = evaluate();
    require(after.arcLengthPulse && std::abs(after.arcLengthPulse->wavePhase - 0.5f) < 1.0e-6f &&
                after.emissiveScale == 1 && after.arcLengthPulse->pulseAmplitude == 0.5f &&
                after.arcLengthPulse->solitonWidth == 0.125f,
            "hot selection must change motion using existing channel data, time and draw values");
    const auto disabled = evaluate(false);
    require(disabled.emissiveScale == 1 && !disabled.arcLengthPulse,
            "path selection must not override animation-off baseline");
    require(!control.updateToggle(false), "releasing P must keep returning motion");
    channel.mode = LivingAnimationMode::Breathing;
    channel.baseEmissive = {0.5f, 0.25f, 0.125f};
    channel.pulseFrequencyHz = 1;
    const auto breathing = evaluate();
    require(control.updateToggle(true), "next press must restore looping motion");
    const auto sameBreathing = evaluate();
    require(breathing.emissiveScale == sameBreathing.emissiveScale &&
                !breathing.arcLengthPulse && !sameBreathing.arcLengthPulse,
            "hot pulse path must not change breathing");
}
} // namespace

int main() {
    testSelectionAndKeyEdges();
    testResidentEvaluatorSelection();
    std::cout << "Showcase pulse control: " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
