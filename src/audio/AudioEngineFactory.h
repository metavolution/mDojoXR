#pragma once

// makeAudioEngine — construction boundary for the concrete audio backend.
//
// It consumes already-resolved, app-independent intent. Policy: when playback
// is enabled, try the platform backend (MiniaudioEngine today); if it is not
// compiled or the device cannot open, return a started NullAudioEngine. When
// playback is disabled, construct the silent sink directly. Callers therefore
// never branch on backend availability and the audio layer never includes
// AppOptions.

#include <memory>

#include "audio/AudioEngine.h"
#include "audio/AudioEngineConfig.h"

namespace mdojo::audio {

std::unique_ptr<AudioEngine> makeAudioEngine(AudioEngineConfig config);

}  // namespace mdojo::audio
