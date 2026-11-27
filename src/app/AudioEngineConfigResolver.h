#pragma once

// Composition-edge mapping from raw launch syntax to audio construction intent.
// Keep AppOptions knowledge here so the audio subsystem remains reusable and
// dependency-direction stays app -> audio, never audio -> app.

#include "app/AppOptions.h"
#include "audio/AudioEngineConfig.h"

namespace mdojo {

[[nodiscard]] inline audio::AudioEngineConfig resolveAudioEngineConfig(
    const AppOptions& options) noexcept {
    return {.playbackEnabled = !options.mute};
}

}  // namespace mdojo
