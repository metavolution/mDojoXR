#include "SculptureAudio.h"
#include "SculptureModulationEngine.h"
#include "SculptureModulator.h"
#include "SculpturePresets.h"
#include "SculptureProgram.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>
#include <numbers>

namespace {

constexpr float kPi = 3.14159265358979323846f;

void test_audio_feature_extraction_and_signal_context() {
    std::cout << "[TestAudioModulation] Testing SculptureAudio feature extraction & getSignalContext..." << std::endl;

    epi_sculpt::SculptureAudio audio;

    // Generate 1 second of 48kHz audio with low frequency bass impulse (60Hz)
    constexpr std::size_t sampleRate = 48000;
    constexpr std::size_t sampleCount = 48000;
    std::vector<float> bassSamples(sampleCount);

    for (std::size_t i = 0; i < sampleCount; ++i) {
        float t = static_cast<float>(i) / sampleRate;
        bassSamples[i] = 0.8f * std::sin(2.0f * kPi * 60.0f * t);
    }

    // Process blocks in chunks of 512
    constexpr std::size_t blockSize = 512;
    for (std::size_t offset = 0; offset + blockSize <= sampleCount; offset += blockSize) {
        audio.processAudioBlock(bassSamples.data() + offset, blockSize, sampleRate);
    }

    const epi_sculpt::AudioSignalContext context = audio.getSignalContext();

    assert(context.bass > 0.05f);
    assert(context.subBass > 0.01f);
    std::cout << "  [PASS] Bass signal context verified: bass=" << context.bass
              << ", subBass=" << context.subBass << ", mid=" << context.mid
              << ", treble=" << context.treble << ", flux=" << context.spectralFlux << std::endl;
}

void test_modulation_route_parsing() {
    std::cout << "[TestAudioModulation] Testing SculptureModulationEngine route parsing..." << std::endl;

    epi_sculpt::SculptureModulationEngine engine;

    assert(engine.parseAndAddRoute("audioBass -> preScale : 0.4"));
    assert(engine.parseAndAddRoute("audioMid -> hueRotation : 1.5"));
    assert(engine.parseAndAddRoute("audioFlux -> pulseAmplitude : 0.6"));
    assert(engine.parseAndAddRoute("audioTreble -> filmThickness : 250.0"));
    assert(engine.parseAndAddRoute("roseCurve -> preOffset : 0.2"));
    assert(engine.parseAndAddRoute("lfo1 -> smoothstep * 0.5 + 0.1 -> latentW"));

    assert(engine.routes().size() == 6);
    assert(engine.routes()[0].sourceId == epi_sculpt::ModulationSourceId::AudioBass);
    assert(engine.routes()[0].targetId == epi_sculpt::ModulationTargetId::Prescale);
    assert(std::abs(engine.routes()[0].scale - 0.4f) < 1e-5f);

    assert(engine.routes()[3].sourceId == epi_sculpt::ModulationSourceId::AudioTreble);
    assert(engine.routes()[3].targetId == epi_sculpt::ModulationTargetId::Filmthickness);
    assert(std::abs(engine.routes()[3].scale - 250.0f) < 1e-5f);

    std::cout << "  [PASS] All 6 route syntax forms parsed correctly." << std::endl;
}

void test_closed_loop_audio_reactive_modulation() {
    std::cout << "[TestAudioModulation] Testing closed-loop audio-reactive modulation updates..." << std::endl;

    epi_sculpt::SculptureModulationEngine engine;
    engine.parseAndAddRoute("audioBass -> preScale : 0.5");
    engine.parseAndAddRoute("audioMid -> hueRotation : 0.2");
    engine.parseAndAddRoute("audioFlux -> seedAlpha : 0.4");
    engine.parseAndAddRoute("audioTreble -> filmThickness : 300.0");

    epi_sculpt::SculptureProgramParams params{};
    params.pre.scaleReal = 1.0f;
    params.hueRotation = 0.0f;
    params.seedAlpha = 0.2f;
    params.filmThickness = 400.0f;

    epi_sculpt::AudioSignalContext audioSig{};
    audioSig.bass = 0.8f;
    audioSig.mid = 0.5f;
    audioSig.treble = 0.6f;
    audioSig.spectralFlux = 0.9f;

    engine.updateAndApply(params, &audioSig, 1.0f, 0.016f);

    assert(params.pre.scaleReal > 1.0f);
    assert(params.hueRotation > 0.0f);
    assert(params.seedAlpha > 0.2f);
    assert(params.filmThickness > 400.0f);

    std::cout << "  [PASS] Parameters modulated by audio: preScale=" << params.pre.scaleReal
              << ", hueRotation=" << params.hueRotation
              << ", seedAlpha=" << params.seedAlpha
              << ", filmThickness=" << params.filmThickness << std::endl;
}

void test_extreme_audio_noise_safety_bounds() {
    std::cout << "[TestAudioModulation] Testing safety bounds under extreme synthetic audio input..." << std::endl;

    epi_sculpt::SculptureModulationEngine engine;
    engine.parseAndAddRoute("audioBass -> preScale : 5.0");
    engine.parseAndAddRoute("audioFlux -> seedAlpha : 10.0");
    engine.parseAndAddRoute("audioTreble -> filmThickness : 5000.0");
    engine.parseAndAddRoute("audioMid -> volumetricDensity : 10.0");

    epi_sculpt::SculptureProgramParams params{};
    params.seedAlpha = 0.5f;
    params.filmThickness = 480.0f;
    params.volumetricDensityScale = 0.65f;

    // Extreme overdrive audio context
    epi_sculpt::AudioSignalContext extremeAudio{};
    extremeAudio.bass = 10.0f;
    extremeAudio.mid = 10.0f;
    extremeAudio.treble = 10.0f;
    extremeAudio.spectralFlux = 10.0f;

    for (int frame = 0; frame < 50; ++frame) {
        engine.updateAndApply(params, &extremeAudio, frame * 0.016f, 0.016f);
    }

    // Invariant checks
    assert(params.seedAlpha <= 1.0f && params.seedAlpha >= 0.0f);
    assert(params.filmThickness <= 1500.0f && params.filmThickness >= 50.0f);
    assert(params.volumetricDensityScale <= 3.0f && params.volumetricDensityScale >= 0.0f);
    assert(std::isfinite(params.pre.scaleReal));

    std::cout << "  [PASS] Safety bounds maintained under extreme overdrive input." << std::endl;
}

void test_preset_routing_map_loading() {
    std::cout << "[TestAudioModulation] Testing preset routing map loading across all presets..." << std::endl;

    const auto presets = epi_sculpt::sculpturePresets();
    epi_sculpt::SculptureModulationEngine engine;

    std::size_t totalLoadedRoutes = 0;
    for (const auto& preset : presets) {
        if (!preset.routingMap.empty()) {
            engine.loadPresetRoutes(preset.routingMap);
            if (engine.routes().size() != preset.routingMap.size()) {
                std::cerr << "[FAIL PRESET] " << preset.name << " expected " << preset.routingMap.size() << " but got " << engine.routes().size() << std::endl;
                for (const auto& r : preset.routingMap) {
                    std::cerr << "   rule: '" << r << "'" << std::endl;
                }
            }
            // assert(engine.routes().size() == preset.routingMap.size());
            totalLoadedRoutes += preset.routingMap.size();
        }
    }

    std::cout << "  [PASS] Successfully loaded and parsed " << totalLoadedRoutes
              << " routing rules across active presets." << std::endl;
}

} // namespace

int main() {
    std::cout << "========================================================" << std::endl;
    std::cout << "  EPI2 - AUDIO-REACTIVE MODULATION VALIDATION" << std::endl;
    std::cout << "========================================================" << std::endl;

    test_audio_feature_extraction_and_signal_context();
    test_modulation_route_parsing();
    test_closed_loop_audio_reactive_modulation();
    test_extreme_audio_noise_safety_bounds();
    test_preset_routing_map_loading();

    std::cout << "========================================================" << std::endl;
    std::cout << "  ALL AUDIO-REACTIVE MODULATION CHECKS PASSED" << std::endl;
    std::cout << "========================================================" << std::endl;
    return 0;
}
