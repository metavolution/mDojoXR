#pragma once

// MiniaudioEngine — the cross-platform device sink, on the vendored miniaudio.
//
// One backend for every target: miniaudio selects PulseAudio→ALSA at runtime on
// Linux and AAudio→OpenSL on Android, from the same code — so this single class
// replaces both a Linux-specific and an Android-specific sink. It is a pure
// *device* adapter: miniaudio owns the audio thread and pulls samples through a
// data callback, which we fill from the shared Synth::Mixer. All the interesting
// audio work (mixing, sound design, spatialization) stays backend-free.
//
// Compiled in every build (mirroring OpenXR/PulseAudio before it): with
// MDOJO_HAS_MINIAUDIO it opens a real device; without the vendored header,
// start() returns false and the factory falls back to NullAudioEngine. All
// miniaudio state lives behind a PIMPL so this header never includes the 90k-line
// library.

#include "audio/AudioEngine.h"

namespace mdojo::audio {

class MiniaudioEngine final : public AudioEngine {
public:
    MiniaudioEngine();
    ~MiniaudioEngine() override;

    MiniaudioEngine(const MiniaudioEngine&) = delete;
    MiniaudioEngine& operator=(const MiniaudioEngine&) = delete;

    bool start() override;
    void submit(const PlayRequest& request) override;
    void stop() noexcept override;
    const char* backendName() const override { return "miniaudio"; }

private:
    struct Impl;
    Impl* m_impl = nullptr;  // null until start() succeeds
};

}  // namespace mdojo::audio
