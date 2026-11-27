#pragma once

// AudioEngine — the backend-agnostic sink the app submits play requests to.
//
// The whole audio subsystem is layered so the platform detail lives behind this
// one interface:
//
//   gameplay ── PresentationCue ──▶ CueAudio.spatializeCue ──▶ PlayRequest
//                                                             │  submit()
//                                                             ▼
//                                    ┌──────── AudioEngine (this) ────────┐
//                                    │  Synth::Mixer renders the voices    │
//                                    ├─────────────────────────────────────┤
//                                    │ NullAudioEngine   (headless / mute)  │
//                                    │ MiniaudioEngine   (Linux + Android,  │
//                                    │                    vendored miniaudio)│
//                                    └─────────────────────────────────────┘
//
// The Mixer + SoundBank + spatialiser are shared by every backend; a new
// platform only implements the device sink (open stream, pull mixed samples).
// submit() is called from the game thread and must be safe to call before/after
// start()/stop() — a disabled engine simply drops requests.

#include "audio/CueAudio.h"

namespace mdojo::audio {

class AudioEngine {
public:
    virtual ~AudioEngine() = default;

    // Open the device and begin mixing. Returns false when no device is
    // available; the caller keeps the engine and audio is simply silent.
    virtual bool start() = 0;

    // Queue a spatialised sound. Thread-safe; a no-op when not started.
    virtual void submit(const PlayRequest& request) = 0;

    // Stop mixing and release the device. Idempotent.
    virtual void stop() noexcept = 0;

    // Human-readable app-level backend id for the startup log ("miniaudio", "null").
    virtual const char* backendName() const = 0;
};

// The always-available sink: accepts and discards everything. Used when audio is
// muted (--mute), when no backend is compiled in, or when the device fails to
// open — so the rest of the app never has to null-check the engine.
class NullAudioEngine final : public AudioEngine {
public:
    bool start() override { return true; }
    void submit(const PlayRequest&) override {}
    void stop() noexcept override {}
    const char* backendName() const override { return "null"; }
};

}  // namespace mdojo::audio
