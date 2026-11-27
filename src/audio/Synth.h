#pragma once

// Synth — a tiny procedural audio core: no sample assets, just oscillators.
//
// Why procedural? mDojoXR ships no .wav files, and a handful of arcade "tells"
// (a rev, a pew, a ping) are cheaper to *generate* than to author, load, and
// decode — and the maths is legible, which suits the educational charter. This
// file is the backend-agnostic heart of the audio system: it turns note-like
// `Voice` specs into interleaved stereo float samples. The same `Mixer` renders
// identically whether the sink is PulseAudio/ALSA (desktop) or AAudio/OpenSL
// (Android) — only the code that *drains* it into a device differs.
//
// Signal chain per voice, evaluated per sample:
//
//   phase  += f(t)/sampleRate           (oscillator; f glides freqStart→freqEnd)
//   s       = waveform(phase)            (sine / saw / square / white noise)
//   s      *= envelope(t)               (linear attack / sustain / release)
//   s      *= gain
//   L,R    += s * equalPowerPan(pan)     (constant-power stereo placement)
//
// No wall-clock and no shared RNG on the hot path: noise uses a per-mixer LCG,
// so a given call sequence renders deterministically.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include <glm/gtc/constants.hpp>

#include "gameplay/PresentationCue.h"

namespace mdojo::audio {

enum class Wave { Sine, Saw, Square, Noise };

// A single synthesised note. Frequency glides linearly start→end over duration,
// which is what makes a "rev" (rising saw) or a "chirp" (falling square) read as
// motion rather than a flat beep.
struct Voice {
    Wave  wave      = Wave::Sine;
    float freqStart = 440.0f;  // Hz at t = 0
    float freqEnd   = 440.0f;  // Hz at t = duration
    float duration  = 0.15f;   // seconds
    float gain      = 0.5f;    // peak amplitude, 0..1
    float attack    = 0.01f;   // fade-in seconds (no click on onset)
    float release   = 0.05f;   // fade-out seconds (no click on tail)
    float pan       = 0.0f;    // -1 hard-left … 0 centre … +1 hard-right
};

// SoundBank — the "sound design": maps a gameplay CueId to a Voice. Kept in the
// audio layer (presentation), so tuning a sound never touches gameplay. `pan`
// is filled in later by the spatialiser; the bank only sets timbre.
inline Voice voiceForCue(CueId id) {
    switch (id) {
        case CueId::MarksmanCharge:  // rising sine whine = a ranged shot winding up
            return {Wave::Sine,  500.0f, 1150.0f, 0.45f, 0.30f, 0.10f, 0.10f, 0.0f};
        case CueId::BuzzsawRev:      // rising saw = the menacing rev-up tell
            return {Wave::Saw,    60.0f, 150.0f, 0.50f, 0.55f, 0.06f, 0.12f, 0.0f};
        case CueId::BuzzsawLunge:    // falling saw = the committed whoosh
            return {Wave::Saw,   150.0f,  70.0f, 0.28f, 0.60f, 0.01f, 0.10f, 0.0f};
        case CueId::BoltFire:        // short bright square = pew
            return {Wave::Square, 820.0f, 520.0f, 0.08f, 0.32f, 0.005f, 0.04f, 0.0f};
        case CueId::BoltDeflect:     // upward sine ping = a clean parry
            return {Wave::Sine, 1300.0f, 1850.0f, 0.10f, 0.40f, 0.004f, 0.05f, 0.0f};
        case CueId::DroneDestroyed:  // downward square chirp = an ordinary kill
            return {Wave::Square, 420.0f, 110.0f, 0.22f, 0.48f, 0.005f, 0.10f, 0.0f};
        case CueId::MeleeStopUngraded: // compact soft descending tone: interception, NOT a cut
            return {Wave::Sine, 340.0f, 245.0f, 0.13f, 0.27f, 0.006f, 0.075f, 0.0f};
        case CueId::ModeledArcadeCut:  // bright two-frequency rise: explicit GAME-model cut
            return {Wave::Sine, 680.0f, 1260.0f, 0.21f, 0.43f, 0.006f, 0.12f, 0.0f};
        case CueId::PlayerHit:       // low noise thud = damage
            return {Wave::Noise, 140.0f,  90.0f, 0.18f, 0.60f, 0.002f, 0.09f, 0.0f};
        case CueId::OffHandBlock:    // warm falling sine thump = a solid guard, not a hit
            return {Wave::Sine,  260.0f, 150.0f, 0.14f, 0.42f, 0.006f, 0.07f, 0.0f};
        case CueId::PracticeTargetHit: // bright rising ping = a clean free-play target cut
            return {Wave::Sine,  720.0f, 1320.0f, 0.12f, 0.38f, 0.003f, 0.08f, 0.0f};
        case CueId::PracticeRoundComplete: // longer resolving chime layered over the fifth cut
            return {Wave::Sine,  560.0f,  980.0f, 0.34f, 0.34f, 0.008f, 0.18f, 0.0f};
        case CueId::BasicDrillComplete: // broader resolving rise = full Reach/Defense/Mixed cycle
            return {Wave::Sine,  392.0f,  988.0f, 0.52f, 0.42f, 0.010f, 0.24f, 0.0f};
        case CueId::BasicPlayerDefeated: // low descending impact = unmistakable temporary defeat
            return {Wave::Noise,  180.0f,   55.0f, 0.42f, 0.62f, 0.004f, 0.24f, 0.0f};
        case CueId::BasicPlayerRecovered: // compact upward resolve = safe return to play
            return {Wave::Sine,  330.0f,  660.0f, 0.30f, 0.34f, 0.010f, 0.16f, 0.0f};
        case CueId::WellnessStationReached: // soft upward chime = a calm guided reach
            return {Wave::Sine,  330.0f,  495.0f, 0.18f, 0.26f, 0.012f, 0.10f, 0.0f};
        case CueId::WellnessBreathInhale:   // low-to-high sine = deliberate expansion
            return {Wave::Sine,  220.0f,  330.0f, 0.32f, 0.16f, 0.025f, 0.16f, 0.0f};
        case CueId::WellnessBreathExhale:   // high-to-low counterpart = quiet settling
            return {Wave::Sine,  330.0f,  220.0f, 0.32f, 0.16f, 0.025f, 0.16f, 0.0f};
        case CueId::WellnessHoldComplete:   // warm resolving chime = stillness honoured
            return {Wave::Sine,  440.0f,  660.0f, 0.28f, 0.30f, 0.015f, 0.14f, 0.0f};
        case CueId::MovementPrompt: // quiet two-note-like rising cue = notice a coaching nudge
            return {Wave::Sine,  523.0f,  659.0f, 0.16f, 0.16f, 0.012f, 0.09f, 0.0f};
        case CueId::ReachFocus: // soft chime = the reach map has one clear next direction
            return {Wave::Sine,  392.0f,  494.0f, 0.20f, 0.13f, 0.016f, 0.12f, 0.0f};
        case CueId::ReachCalibrationSampling: // quiet onset = explicit measurement started
            return {Wave::Sine,  349.0f,  440.0f, 0.12f, 0.12f, 0.010f, 0.07f, 0.0f};
        case CueId::ReachCalibrationCommitted: // resolving upward chime = reference accepted
            return {Wave::Sine,  523.0f,  784.0f, 0.24f, 0.24f, 0.012f, 0.14f, 0.0f};
        case CueId::ReachCalibrationRejected: // low soft fall = retry, not a gameplay penalty
            return {Wave::Sine,  247.0f,  185.0f, 0.18f, 0.15f, 0.010f, 0.10f, 0.0f};
        case CueId::TrackingResumed: // quiet resolve = tracking ready; resume gently
            return {Wave::Sine,  330.0f,  440.0f, 0.20f, 0.13f, 0.016f, 0.12f, 0.0f};
    }
    return {};  // unreachable; keeps the compiler happy
}

// Mixer — sums a bounded set of active voices into a stereo buffer. Voices are
// fire-and-forget: trigger() starts one, render() advances and retires them.
class Mixer {
public:
    static constexpr std::size_t kMaxVoices = 24;

    explicit Mixer(int sampleRate = 44100) : m_sampleRate(sampleRate) {}

    int sampleRate() const { return m_sampleRate; }
    std::size_t activeVoices() const { return m_count; }

    // Start a voice. If the pool is full the oldest is evicted, so a burst of
    // cues never silently drops the *newest* (most relevant) sound.
    void trigger(const Voice& v) {
        Active a;
        a.voice = v;
        a.t     = 0.0f;
        a.phase = 0.0f;
        // A voice's pan does not change after trigger. Equal-power gains can
        // be calculated once instead of invoking trigonometry per sample.
        const float angle = (v.pan * 0.5f + 0.5f) * glm::half_pi<float>();
        a.panLeft = std::cos(angle);
        a.panRight = std::sin(angle);
        if (m_count < kMaxVoices) {
            m_active[m_count++] = a;
        } else {
            // Voices adopted in one callback have equal elapsed time. Keep
            // insertion order so ties cannot repeatedly evict the newest slot.
            // retireFinished also preserves this order; the bounded shift is
            // needed only when the voice pool is full.
            for (std::size_t i = 1; i < m_count; ++i)
                m_active[i - 1] = m_active[i];
            m_active[m_count - 1] = a;
        }
    }

    // Render `frames` interleaved stereo samples into `out` (length 2*frames),
    // overwriting it. Retired voices are compacted out. Output is soft-limited
    // to [-1, 1] so a stacked chord can't clip the device.
    void render(float* out, int frames) {
        const float dt = 1.0f / static_cast<float>(m_sampleRate);
        for (int f = 0; f < frames; ++f) {
            float left = 0.0f, right = 0.0f;
            for (std::size_t i = 0; i < m_count; ++i) {
                Active& a = m_active[i];
                const float s = sampleVoice(a) * a.voice.gain;
                left  += s * a.panLeft;
                right += s * a.panRight;
                a.t += dt;
            }
            out[2 * f]     = softClip(left);
            out[2 * f + 1] = softClip(right);
            retireFinished();
        }
    }

private:
    struct Active {
        Voice voice;
        float t     = 0.0f;  // seconds since trigger
        float phase = 0.0f;  // oscillator phase in cycles [0,1)
        float panLeft = 1.0f;
        float panRight = 0.0f;
    };

    float sampleVoice(Active& a) {
        const Voice& v = a.voice;
        const float frac = v.duration > 0.0f
            ? std::clamp(a.t / v.duration, 0.0f, 1.0f) : 1.0f;
        const float freq = v.freqStart + (v.freqEnd - v.freqStart) * frac;
        a.phase += freq / static_cast<float>(m_sampleRate);
        a.phase -= std::floor(a.phase);  // wrap to [0,1)

        float osc = 0.0f;
        switch (v.wave) {
            case Wave::Sine:   osc = std::sin(a.phase * glm::two_pi<float>()); break;
            case Wave::Saw:    osc = 2.0f * a.phase - 1.0f; break;             // /|/|
            case Wave::Square: osc = a.phase < 0.5f ? 1.0f : -1.0f; break;      // ⊓⊔
            case Wave::Noise:  osc = whiteNoise(); break;
        }
        return osc * envelope(v, a.t);
    }

    // Trapezoidal amplitude envelope: ramp up over `attack`, hold, ramp down
    // over the final `release`. Prevents the click a bare on/off gate makes.
    static float envelope(const Voice& v, float t) {
        if (t >= v.duration) return 0.0f;
        if (t < v.attack && v.attack > 0.0f) return t / v.attack;
        const float relStart = v.duration - v.release;
        if (v.release > 0.0f && t > relStart) return (v.duration - t) / v.release;
        return 1.0f;
    }

    // Deterministic white noise in [-1,1] via a member LCG (no global RNG).
    float whiteNoise() {
        m_rng = m_rng * 1664525u + 1013904223u;
        return static_cast<float>(m_rng >> 8) * (2.0f / 16777216.0f) - 1.0f;
    }

    static float softClip(float x) { return std::clamp(x, -1.0f, 1.0f); }

    void retireFinished() {
        std::size_t w = 0;
        for (std::size_t i = 0; i < m_count; ++i) {
            if (m_active[i].t < m_active[i].voice.duration) {
                if (w != i) m_active[w] = m_active[i];
                ++w;
            }
        }
        m_count = w;
    }

    int         m_sampleRate;
    Active      m_active[kMaxVoices];
    std::size_t m_count = 0;
    uint32_t    m_rng   = 0x1234567u;
};

}  // namespace mdojo::audio
