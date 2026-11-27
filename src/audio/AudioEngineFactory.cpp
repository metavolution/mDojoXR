#include "audio/AudioEngineFactory.h"

#include "audio/MiniaudioEngine.h"

namespace mdojo::audio {

std::unique_ptr<AudioEngine> makeAudioEngine(AudioEngineConfig config) {
    if (config.playbackEnabled) {
        auto engine = std::make_unique<MiniaudioEngine>();
        if (engine->start()) return engine;
        // Backend absent or device unavailable -> fall through to silent sink.
    }
    auto silent = std::make_unique<NullAudioEngine>();
    silent->start();
    return silent;
}

}  // namespace mdojo::audio
