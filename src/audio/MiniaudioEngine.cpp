#include "audio/MiniaudioEngine.h"

#include <cstdio>

#ifdef MDOJO_HAS_MINIAUDIO
#include <mutex>

#include "miniaudio.h"  // declarations only; implementation lives in miniaudio_impl.cpp

#include "audio/BoundedPlayQueue.h"
#include "audio/Synth.h"
#endif

namespace mdojo::audio {

#ifdef MDOJO_HAS_MINIAUDIO

// Device + mixer state. miniaudio runs the audio thread and invokes dataCallback
// on it; the mixer is touched only there. The game thread only pushes bounded
// requests to `queue` under `queueMutex`.
struct MiniaudioEngine::Impl {
#ifdef __ANDROID__
    // Quest/Android playback is conventionally 48 kHz; requesting it directly
    // avoids an unnecessary 44.1 -> 48 kHz device resample on the mobile path.
    static constexpr ma_uint32 kSampleRate = 48000;
#else
    static constexpr ma_uint32 kSampleRate = 44100;
#endif

    ma_device                device{};
    bool                     open = false;
    Mixer                    mixer{static_cast<int>(kSampleRate)};
    std::mutex               queueMutex;
    BoundedPlayQueue         queue;

    // Audio-thread entry point: adopt queued requests as voices, then render one
    // block straight into miniaudio's f32 stereo output buffer.
    static void dataCallback(ma_device* dev, void* out, const void* /*in*/,
                             ma_uint32 frameCount) {
        auto* self = static_cast<Impl*>(dev->pUserData);
        {
            std::lock_guard<std::mutex> lk(self->queueMutex);
            PlayRequest request;
            while (self->queue.pop(request)) self->mixer.trigger(voiceForRequest(request));
        }
        self->mixer.render(static_cast<float*>(out), static_cast<int>(frameCount));
    }

    bool start() {
        ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
        cfg.playback.format   = ma_format_f32;   // matches Mixer's [-1,1] float output
        cfg.playback.channels = 2;               // interleaved stereo
        cfg.sampleRate        = kSampleRate;
        cfg.performanceProfile = ma_performance_profile_low_latency;
        cfg.dataCallback      = &Impl::dataCallback;
        cfg.pUserData         = this;

        if (ma_device_init(nullptr, &cfg, &device) != MA_SUCCESS) {
            std::fprintf(stderr, "[mdojoxr::audio] miniaudio device init failed\n");
            return false;
        }
        if (ma_device_start(&device) != MA_SUCCESS) {
            std::fprintf(stderr, "[mdojoxr::audio] miniaudio device start failed\n");
            ma_device_uninit(&device);
            return false;
        }
        open = true;
        return true;
    }

    void stop() noexcept {
        if (open) {
            ma_device_uninit(&device);  // stops the callback thread and releases the device
            open = false;
        }
    }
};

MiniaudioEngine::MiniaudioEngine() = default;
MiniaudioEngine::~MiniaudioEngine() { stop(); }

bool MiniaudioEngine::start() {
    if (m_impl) return true;
    m_impl = new Impl();
    if (!m_impl->start()) {
        delete m_impl;
        m_impl = nullptr;
        return false;
    }
    return true;
}

void MiniaudioEngine::submit(const PlayRequest& request) {
    if (!m_impl || request.gain <= 0.0f) return;
    std::lock_guard<std::mutex> lk(m_impl->queueMutex);
    // BoundedPlayQueue evicts only the oldest pending tell on overflow, so
    // recovery plays the current situation instead of stale gameplay history.
    (void)m_impl->queue.push(request);
}

void MiniaudioEngine::stop() noexcept {
    if (!m_impl) return;
    m_impl->stop();
    delete m_impl;
    m_impl = nullptr;
}

#else  // !MDOJO_HAS_MINIAUDIO — compiled as an "unavailable" stub.

MiniaudioEngine::MiniaudioEngine() = default;
MiniaudioEngine::~MiniaudioEngine() = default;

bool MiniaudioEngine::start() {
    std::fprintf(stderr,
                 "[mdojoxr::audio] built without miniaudio — running silent\n");
    return false;
}
void MiniaudioEngine::submit(const PlayRequest&) {}
void MiniaudioEngine::stop() noexcept {}

#endif

}  // namespace mdojo::audio
