#include "../3dEpiSculpTMorph/SculptureAudio.h"
#include "../3dEpiSculpTMorph/SculptureModulator.h"
#include "../3dEpiSculpTMorph/SculpturePresets.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

using namespace epi_sculpt;

int main() {
    std::cout << "[TestAudioReactive] Starting audio-reactive multi-band verification...\n";

    const std::uint32_t sampleRate = 48000;
    const std::size_t blockSize = 1024;

    // Safety invariant: constructing the optional subsystem is silent and
    // acquires no device. Offline synthesis only becomes audible after an
    // explicit mode and gain opt-in.
    {
        static_assert(!kSculptureAudioEnabledByDefault);
        SculptureAudio audio;
        assert(audio.getSonificationMode() == SonificationMode::Mute);
        assert(audio.getSonificationVolume() == 0.0f);
        std::vector<float> silentBlock(256, 1.0f);
        audio.generateAudioBlock(silentBlock.data(), silentBlock.size() / 2U);
        for (const float sample : silentBlock) {
            assert(sample == 0.0f && "Default sonification must be silent");
        }
    }

    // Test 1: Low frequency 60 Hz tone should activate Bass / SubBass strongly
    {
        SculptureAudio audio;
        std::vector<float> bassWave(blockSize * 4);
        for (std::size_t i = 0; i < bassWave.size(); ++i) {
            float t = static_cast<float>(i) / sampleRate;
            bassWave[i] = 0.5f * std::sin(2.0f * 3.14159265f * 60.0f * t);
        }
        audio.processAudioBlock(bassWave.data(), bassWave.size(), sampleRate);

        float bass = audio.getBand(AudioBand::Bass);
        float treble = audio.getBand(AudioBand::Treble);
        std::cout << "  60Hz Tone -> Bass: " << bass << ", Treble: " << treble << "\n";
        assert(bass > treble && "Bass band must dominate over treble for 60Hz tone");
        assert(bass > 0.05f && "Bass energy must be non-zero");
    }

    // Test 2: Mid frequency 1200 Hz tone should activate Mid band strongly
    {
        SculptureAudio audio;
        std::vector<float> midWave(blockSize * 4);
        for (std::size_t i = 0; i < midWave.size(); ++i) {
            float t = static_cast<float>(i) / sampleRate;
            midWave[i] = 0.5f * std::sin(2.0f * 3.14159265f * 1200.0f * t);
        }
        audio.processAudioBlock(midWave.data(), midWave.size(), sampleRate);

        float mid = audio.getBand(AudioBand::Mid);
        float bass = audio.getBand(AudioBand::Bass);
        float treble = audio.getBand(AudioBand::Treble);
        std::cout << "  1200Hz Tone -> Mid: " << mid << ", Bass: " << bass << ", Treble: " << treble << "\n";
        assert(mid > bass && "Mid band must dominate over bass for 1200Hz tone");
        assert(mid > 0.05f && "Mid energy must be non-zero");
    }

    // Test 3: High frequency 8000 Hz tone should activate Treble band strongly
    {
        SculptureAudio audio;
        std::vector<float> highWave(blockSize * 4);
        for (std::size_t i = 0; i < highWave.size(); ++i) {
            float t = static_cast<float>(i) / sampleRate;
            highWave[i] = 0.5f * std::sin(2.0f * 3.14159265f * 8000.0f * t);
        }
        audio.processAudioBlock(highWave.data(), highWave.size(), sampleRate);

        float treble = audio.getBand(AudioBand::Treble);
        float bass = audio.getBand(AudioBand::Bass);
        std::cout << "  8000Hz Tone -> Treble: " << treble << ", Bass: " << bass << "\n";
        assert(treble > bass && "Treble band must dominate over bass for 8000Hz tone");
        assert(treble > 0.05f && "Treble energy must be non-zero");
    }

    // Test 4: Transient onset (step impulse) produces spectral flux
    {
        SculptureAudio audio;
        std::vector<float> impulse(blockSize);
        for (std::size_t i = 0; i < impulse.size(); ++i) {
            impulse[i] = (i < 128) ? 0.9f : 0.0f;
        }
        audio.processAudioBlock(impulse.data(), impulse.size(), sampleRate);

        float flux = audio.getSpectralFlux();
        std::cout << "  Impulse -> Spectral Flux: " << flux << "\n";
        assert(flux > 0.02f && "Spectral flux must detect transient onset");
    }

    // Test 5: Spectrum array retrieval
    {
        SculptureAudio audio;
        std::vector<float> wave(blockSize);
        for (std::size_t i = 0; i < wave.size(); ++i) {
            float t = static_cast<float>(i) / sampleRate;
            wave[i] = 0.4f * std::sin(2.0f * 3.14159265f * 250.0f * t);
        }
        audio.processAudioBlock(wave.data(), wave.size(), sampleRate);

        auto spectrum = audio.getSpectrum();
        std::cout << "  Spectrum Array: [" << spectrum[0] << ", " << spectrum[1] << ", " 
                  << spectrum[2] << ", " << spectrum[3] << "]\n";
        assert(spectrum.size() == 4 && "Spectrum array must provide 4 uniform channels");
    }

    // Test 6: Modulation Router linkage
    {
        SculptureAudio audio;
        std::vector<float> wave(blockSize);
        for (std::size_t i = 0; i < wave.size(); ++i) {
            float t = static_cast<float>(i) / sampleRate;
            wave[i] = 0.4f * std::sin(2.0f * 3.14159265f * 250.0f * t);
        }
        audio.processAudioBlock(wave.data(), wave.size(), sampleRate);

        ModulationRouter router;
        SculptureProgramParams params{};
        params.pre = {1.0f, 0.0f, 0.0f, 0.0f};
        params.hueRotation = 0.0f;
        params.seedPulseAmplitude = 0.2f;

        router.addLink([&audio](float /*t*/) { return audio.getBand(AudioBand::Bass); },
                       router.resolveTarget("preScale"), 0.5f);
        router.addLink([&audio](float /*t*/) { return audio.getBand(AudioBand::Mid); },
                       router.resolveTarget("hueRotation"), 2.0f);
        router.addLink([&audio](float /*t*/) { return audio.getSpectralFlux(); },
                       router.resolveTarget("pulseAmplitude"), 1.0f);

        assert(router.linkCount() == 3 && "All 3 links must be registered");

        router.apply(params, 0.0f);
        std::cout << "  After Modulation -> pre.scaleReal: " << params.pre.scaleReal 
                  << ", hueRotation: " << params.hueRotation 
                  << ", pulseAmplitude: " << params.seedPulseAmplitude << "\n";

        assert(params.pre.scaleReal >= 1.0f && "preScale must be modulated positively");
    }

    // Test 7: Sonification Engine - Offline Stereo Synthesis & DroneFM
    {
        SculptureAudio audio;
        audio.setSonificationMode(SonificationMode::DroneFM);
        audio.setSonificationVolume(0.5f);
        audio.updateSonificationState(0.75f, 0.85f, 0.5f, 0.2f, 0U);

        std::vector<float> stereoOut(blockSize * 2, 0.0f);
        audio.generateAudioBlock(stereoOut.data(), blockSize, sampleRate);

        float maxAmp = 0.0f;
        for (float s : stereoOut) {
            assert(std::isfinite(s) && "Audio samples must be finite");
            maxAmp = std::max(maxAmp, std::abs(s));
        }
        assert(maxAmp > 0.01f && maxAmp <= 1.0f && "DroneFM must generate bounded audible waveform");
        std::cout << "  [PASS] Sonification DroneFM peak amplitude: " << maxAmp << "\n";
    }

    // Test 8: Sonification Engine - Harmonic Modal Resonator & InnerMap Coupling
    {
        SculptureAudio audio;
        audio.setSonificationMode(SonificationMode::HarmonicModal);
        audio.setSonificationVolume(0.6f);
        // Sinh inner map (odd harmonics)
        audio.updateSonificationState(0.9f, 0.9f, 0.8f, 0.5f, 5U);

        std::vector<float> stereoOut(blockSize * 2, 0.0f);
        audio.generateAudioBlock(stereoOut.data(), blockSize, sampleRate);

        float maxAmp = 0.0f;
        for (float s : stereoOut) {
            assert(std::isfinite(s) && "Modal samples must be finite");
            maxAmp = std::max(maxAmp, std::abs(s));
        }
        assert(maxAmp > 0.01f && maxAmp <= 1.0f && "HarmonicModal must generate rich modal sound");
        std::cout << "  [PASS] Sonification HarmonicModal peak amplitude: " << maxAmp << "\n";
    }

    // Test 9: Sonification Engine - ChromaChord & Mute Invariants
    {
        SculptureAudio audio;
        audio.setSonificationMode(SonificationMode::ChromaChord);
        audio.setSonificationVolume(0.4f);
        audio.updateSonificationState(0.5f, 0.6f, 0.3f, 0.1f, 0U);

        std::vector<float> stereoOut(blockSize * 2, 0.0f);
        audio.generateAudioBlock(stereoOut.data(), blockSize, sampleRate);
        float chordAmp = 0.0f;
        for (float s : stereoOut) chordAmp = std::max(chordAmp, std::abs(s));
        assert(chordAmp > 0.01f && "ChromaChord must generate harmonic triad");

        // Mute Mode
        audio.setSonificationMode(SonificationMode::Mute);
        std::vector<float> muteOut(blockSize * 2, 1.0f);
        audio.generateAudioBlock(muteOut.data(), blockSize, sampleRate);
        for (float s : muteOut) {
            assert(s == 0.0f && "Mute mode must output exact zero frames");
        }
        std::cout << "  [PASS] Sonification ChromaChord and Mute modes verified.\n";
    }

    std::cout << "[TestAudioReactive] All multi-band audio reactive & sonification checks passed successfully!\n";
    return 0;
}
