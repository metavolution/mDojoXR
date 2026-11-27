#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "audio/AudioEngineConfig.h"
#include "audio/AudioEngineFactory.h"
#include "audio/CueAudio.h"
#include "audio/Synth.h"
#include "gameplay/immortal/MeTaImmOrTaLSystem.h"

// Contract for the combat audio subsystem:
//   - the arena emits spatialisable cues (buzzsaw rev/lunge, kills) and does so
//     deterministically, so a replay reproduces the same soundscape;
//   - the spatialiser places a cue left/right by azimuth and rolls off by
//     distance (and mutes beyond the audible radius);
//   - the synth renders bounded, finite, non-silent audio that ends on time and
//     honours hard stereo panning;
//   - makeAudioEngine() always returns a started, non-null engine: disabled playback (or a
//     device that fails to open) must fall back to a started NullAudioEngine,
//     never a null pointer or an unstarted engine (this file's checks 1-5 above
//     are backend-free; checks 6-7 below cover the factory/fallback contract —
//     compiled here against the miniaudio-absent stub, matching how every other
//     contract test in this suite exercises the degrade path rather than a real
//     device, per tools/run_contract_tests.sh's build convention).

namespace {

using mdojo::CombatArena;
using mdojo::PresentationCue;
using mdojo::CueId;
using mdojo::Drone;
using mdojo::ImmortalLevel;
using mdojo::MeTaImmOrTaLSystem;
using mdojo::TrackingFrame;
using mdojo::audio::AudioEngineConfig;
using mdojo::audio::makeAudioEngine;
using mdojo::audio::Mixer;
using mdojo::audio::PlayRequest;
using mdojo::audio::Voice;
using mdojo::audio::Wave;

constexpr float kDt = 1.0f / 60.0f;

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

TrackingFrame headFrame(bool saberTracked, glm::vec3 saberPos = glm::vec3(0.0f)) {
    TrackingFrame f;
    f.headsetTracked = 1;
    f.headsetPose.position[1] = 1.7f;
    f.rightControllerTracked = saberTracked ? 1 : 0;
    f.rightControllerPose.position[0] = saberPos.x;
    f.rightControllerPose.position[1] = saberPos.y;
    f.rightControllerPose.position[2] = saberPos.z;
    f.rightControllerPose.orientation[3] = 1.0f;
    return f;
}

std::vector<CueId> collectCues(MeTaImmOrTaLSystem& game, const TrackingFrame& f,
                               int frames, double t0 = 0.0) {
    std::vector<CueId> out;
    double t = t0;
    for (int i = 0; i < frames; ++i) {
        t += kDt;
        game.update(t, kDt, kDt, f);
        for (const PresentationCue& c : game.arena().cues()) out.push_back(c.id);
    }
    return out;
}

bool contains(const std::vector<CueId>& v, CueId id) {
    for (CueId c : v) if (c == id) return true;
    return false;
}

// ── 1. Arena emits buzzsaw tells, deterministically ─────────────────────────
bool checkBuzzsawTellsEmittedAndDeterministic() {
    const TrackingFrame f = headFrame(false);  // no saber: watch them rev + lunge
    MeTaImmOrTaLSystem a(ImmortalLevel::Buzzsaw);
    MeTaImmOrTaLSystem b(ImmortalLevel::Buzzsaw);
    const std::vector<CueId> ca = collectCues(a, f, 60 * 5);
    const std::vector<CueId> cb = collectCues(b, f, 60 * 5);

    if (!contains(ca, CueId::BuzzsawRev)) return fail("no BuzzsawRev tell emitted");
    if (!contains(ca, CueId::BuzzsawLunge)) return fail("no BuzzsawLunge cue emitted");
    if (ca != cb) return fail("cue stream diverged between identical runs");
    return true;
}

// The marksman must telegraph before firing: a charge tell (whine) and a rising
// charge glow precede every bolt (§2.2), so ranged attacks are readable.
bool checkMarksmanChargePrecedesShot() {
    MeTaImmOrTaLSystem game(ImmortalLevel::Marksman);
    const TrackingFrame f = headFrame(false);  // no saber: just watch the tell
    bool sawGlow = false;
    int order = 0, firstCharge = -1, firstFire = -1;
    double t = 0.0;
    for (int i = 0; i < 60 * 6; ++i) {
        t += kDt;
        game.update(t, kDt, kDt, f);
        for (const PresentationCue& c : game.arena().cues()) {
            if (c.id == CueId::MarksmanCharge && firstCharge < 0) firstCharge = order;
            if (c.id == CueId::BoltFire && firstFire < 0) firstFire = order;
            ++order;
        }
        for (const Drone& d : game.arena().drones()) {
            const float g = CombatArena::chargeGlow01(d);
            if (g > 0.0f && g <= 1.0f) sawGlow = true;
        }
    }
    if (firstCharge < 0) return fail("marksman never emitted a charge tell");
    if (firstFire < 0) return fail("marksman never fired a bolt");
    if (firstCharge > firstFire) return fail("charge tell did not precede the bolt");
    if (!sawGlow) return fail("charge glow never rose during the telegraph");
    return true;
}

// A held blade in the lunge path should produce a kill cue.
bool checkKillEmitsCue() {
    MeTaImmOrTaLSystem game(ImmortalLevel::Buzzsaw);
    TrackingFrame f = headFrame(false);
    game.update(kDt, kDt, kDt, f);
    if (game.arena().drones().empty()) return fail("buzzsaw level spawned no drones");

    const glm::vec3 head(0.0f, 1.7f, 0.0f);
    const glm::vec3 intercept = glm::mix(game.arena().drones()[0].anchor, head, 0.5f);
    f = headFrame(true, intercept);

    const std::vector<CueId> cues = collectCues(game, f, 60 * 15, kDt);
    if (!contains(cues, CueId::DroneDestroyed)) {
        return fail("holding the blade in the path emitted no DroneDestroyed cue");
    }
    return true;
}

// ── 2. Spatialiser: azimuth → pan, distance → gain ──────────────────────────
bool checkSpatialization() {
    const glm::vec3 ear(0.0f, 1.7f, 0.0f);

    const PlayRequest right = mdojo::audio::spatializeCue({CueId::BoltFire, {5.0f, 1.7f, -1.0f}}, ear);
    const PlayRequest left  = mdojo::audio::spatializeCue({CueId::BoltFire, {-5.0f, 1.7f, -1.0f}}, ear);
    const PlayRequest front = mdojo::audio::spatializeCue({CueId::BoltFire, {0.0f, 1.7f, -3.0f}}, ear);
    if (!(right.pan > 0.2f)) return fail("cue on the right did not pan right");
    if (!(left.pan < -0.2f)) return fail("cue on the left did not pan left");
    if (std::fabs(front.pan) > 0.05f) return fail("cue dead ahead did not centre");

    const PlayRequest near = mdojo::audio::spatializeCue({CueId::BoltFire, {0.0f, 1.7f, -1.0f}}, ear);
    const PlayRequest far  = mdojo::audio::spatializeCue({CueId::BoltFire, {0.0f, 1.7f, -6.0f}}, ear);
    if (!(near.gain > far.gain)) return fail("distance roll-off not applied");
    const PlayRequest beyond = mdojo::audio::spatializeCue({CueId::BoltFire, {0.0f, 1.7f, -50.0f}}, ear);
    if (beyond.gain != 0.0f) return fail("cue beyond audible radius was not muted");
    return true;
}

bool checkSpatializationFiniteBoundary() {
    using mdojo::audio::spatializeCue;
    constexpr float tolerance = 1.0e-5f;
    const float huge = std::numeric_limits<float>::max();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const glm::vec3 origin(0.0f);
    const glm::quat identity(1.0f, 0.0f, 0.0f, 0.0f);
    const auto silent = [](const PlayRequest& r) {
        return r.id == CueId::BoltFire && r.pan == 0.0f && r.gain == 0.0f &&
               std::isfinite(r.pan) && std::isfinite(r.gain);
    };
    for (float invalid : {nan, inf, -inf}) {
        if (!silent(spatializeCue({CueId::BoltFire, {invalid, 0.0f, 0.0f}}, origin, identity)) ||
            !silent(spatializeCue({CueId::BoltFire, origin}, {0.0f, invalid, 0.0f}, identity))) {
            return fail("non-finite cue or listener did not yield a centered silent request");
        }
    }
    if (!silent(spatializeCue({CueId::BoltFire, {huge, 0.0f, 0.0f}},
                             {-huge, 0.0f, 0.0f}, identity))) {
        return fail("overflowing finite position subtraction was not muted");
    }
    const glm::quat yaw = glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    if (!silent(spatializeCue({CueId::BoltFire, {huge, 0.0f, -huge}}, origin, yaw))) {
        return fail("overflowing listener-local rotation was not muted");
    }

    const PresentationCue right{CueId::BoltFire, {2.0f, 0.0f, 0.0f}};
    const auto baseline = spatializeCue(right, origin, identity);
    if (std::fabs(baseline.pan - 1.0f) > tolerance ||
        std::fabs(baseline.gain - (1.0f - 2.0f / mdojo::audio::kMaxAudibleDistance)) > tolerance) {
        return fail("valid spatial audio control changed");
    }
    for (const glm::quat invalid : {glm::quat(0.0f, 0.0f, 0.0f, 0.0f),
                                    glm::quat(nan, 0.0f, 0.0f, 0.0f),
                                    glm::quat(inf, 0.0f, 0.0f, 0.0f),
                                    glm::quat(huge, huge, 0.0f, 0.0f)}) {
        const auto fallback = spatializeCue(right, origin, invalid);
        if (fallback.id != baseline.id || std::fabs(fallback.pan - baseline.pan) > tolerance ||
            std::fabs(fallback.gain - baseline.gain) > tolerance) {
            return fail("invalid orientation did not use identity fallback");
        }
    }
    const auto turned = spatializeCue({CueId::BoltFire, {0.0f, 0.0f, -2.0f}}, origin, yaw);
    const auto scaled = spatializeCue({CueId::BoltFire, {0.0f, 0.0f, -2.0f}}, origin, yaw * 2.0f);
    if (turned.pan < 0.99f || std::fabs(turned.gain - baseline.gain) > tolerance ||
        std::fabs(scaled.pan - turned.pan) > tolerance || std::fabs(scaled.gain - turned.gain) > tolerance) {
        return fail("head-relative panning or orientation normalization changed");
    }
    return true;
}

// ── 3. Synth: bounded, finite, non-silent, ends on time, hard-pans ──────────
bool checkWellnessBreathVoicesAreGentleDirectionalPairs() {
    const Voice inhale = mdojo::audio::voiceForCue(CueId::WellnessBreathInhale);
    const Voice exhale = mdojo::audio::voiceForCue(CueId::WellnessBreathExhale);
    if (inhale.wave != Wave::Sine || exhale.wave != Wave::Sine ||
        inhale.freqEnd <= inhale.freqStart || exhale.freqEnd >= exhale.freqStart ||
        inhale.gain > 0.20f || exhale.gain > 0.20f) {
        return fail("wellness breath voices were not quiet directional sine cues");
    }
    return true;
}

bool checkMovementPromptVoiceIsGentleAndBrief() {
    const Voice prompt = mdojo::audio::voiceForCue(CueId::MovementPrompt);
    if (prompt.wave != Wave::Sine || prompt.freqEnd <= prompt.freqStart ||
        prompt.duration > 0.20f || prompt.gain > 0.20f || prompt.pan != 0.0f) {
        return fail("movement prompt voice was not a brief centred coaching cue");
    }
    return true;
}

bool checkReachFocusVoiceIsGentleAndBrief() {
    const Voice focus = mdojo::audio::voiceForCue(CueId::ReachFocus);
    if (focus.wave != Wave::Sine || focus.freqEnd <= focus.freqStart ||
        focus.duration > 0.25f || focus.gain > 0.16f || focus.pan != 0.0f) {
        return fail("reach-focus voice was not a brief quiet directional chime");
    }
    return true;
}

bool checkReachCalibrationVoicesAreQuietAndSemanticallyDistinct() {
    const Voice sampling = mdojo::audio::voiceForCue(CueId::ReachCalibrationSampling);
    const Voice committed = mdojo::audio::voiceForCue(CueId::ReachCalibrationCommitted);
    const Voice rejected = mdojo::audio::voiceForCue(CueId::ReachCalibrationRejected);
    if (sampling.wave != Wave::Sine || committed.wave != Wave::Sine ||
        rejected.wave != Wave::Sine || sampling.gain > 0.16f ||
        committed.gain > 0.28f || rejected.gain > 0.18f ||
        sampling.freqEnd <= sampling.freqStart ||
        committed.freqEnd <= committed.freqStart ||
        rejected.freqEnd >= rejected.freqStart) {
        return fail("reach-calibration voices lost quiet start/success/retry semantics");
    }
    return true;
}

bool checkSynthRenderBoundedAndTimed() {
    Mixer mix(44100);
    mix.trigger(Voice{Wave::Sine, 440.0f, 440.0f, 0.05f, 1.0f, 0.001f, 0.001f, 0.0f});

    constexpr int kFrames = 4096;  // ~93 ms > the 50 ms voice
    std::vector<float> buf(static_cast<std::size_t>(kFrames) * 2, 0.0f);
    mix.render(buf.data(), kFrames);

    float peak = 0.0f;
    for (float s : buf) {
        if (!std::isfinite(s)) return fail("synth produced a non-finite sample");
        if (s < -1.0f || s > 1.0f) return fail("synth sample out of [-1,1]");
        peak = std::max(peak, std::fabs(s));
    }
    if (peak < 0.05f) return fail("synth was silent");
    if (mix.activeVoices() != 0) return fail("voice outlived its duration");

    // A 50 ms voice ends by frame ~2205; everything from 60 ms on is silence.
    const int silentFrom = 44100 * 60 / 1000;  // 0.06 s > the 0.05 s voice
    for (int i = silentFrom; i < kFrames; ++i) {
        if (std::fabs(buf[2 * i]) > 1e-4f || std::fabs(buf[2 * i + 1]) > 1e-4f) {
            return fail("synth kept producing sound past the voice duration");
        }
    }
    return true;
}

bool checkHardPan() {
    Mixer mix(44100);
    mix.trigger(Voice{Wave::Sine, 440.0f, 440.0f, 0.02f, 1.0f, 0.001f, 0.001f, -1.0f});
    std::vector<float> buf(1024 * 2, 0.0f);
    mix.render(buf.data(), 1024);

    float peakL = 0.0f, peakR = 0.0f;
    for (int i = 0; i < 1024; ++i) {
        peakL = std::max(peakL, std::fabs(buf[2 * i]));
        peakR = std::max(peakR, std::fabs(buf[2 * i + 1]));
    }
    if (peakL < 0.05f) return fail("hard-left voice was silent on the left");
    if (peakR > 1e-4f) return fail("hard-left voice leaked into the right channel");
    return true;
}

bool checkEqualPowerPanAcrossVoiceLifetime() {
    constexpr int sampleRate = 1000;
    for (const float pan : {-1.0f, -0.5f, 0.0f, 0.5f, 1.0f}) {
        Mixer mix(sampleRate);
        // A zero-frequency square gives a constant, unclipped sample and makes
        // the expected channel gains independent of oscillator phase.
        mix.trigger(Voice{Wave::Square, 0.0f, 0.0f, 0.1f, 0.2f, 0.0f, 0.0f, pan});
        std::vector<float> samples(16 * 2);
        mix.render(samples.data(), 16);
        const float angle = (pan * 0.5f + 0.5f) * glm::half_pi<float>();
        const float left = 0.2f * std::cos(angle);
        const float right = 0.2f * std::sin(angle);
        for (std::size_t i = 0; i < samples.size(); i += 2) {
            if (std::fabs(samples[i] - left) > 1e-6f ||
                std::fabs(samples[i + 1] - right) > 1e-6f)
                return fail("equal-power pan changed across the voice lifetime");
        }
        if (std::fabs(left * left + right * right - 0.04f) > 1e-6f)
            return fail("pan changed the expected stereo power");
    }
    return true;
}

bool checkMixerBurstRetainsNewestVoices() {
    Mixer burst(44100);
    Mixer expected(44100);
    constexpr std::size_t kBurst = Mixer::kMaxVoices + 12;
    for (std::size_t i = 0; i < kBurst; ++i) {
        const float freq = 180.0f + static_cast<float>(i) * 23.0f;
        const Voice voice{Wave::Sine, freq, freq, 0.1f, 0.01f, 0.0f, 0.01f,
                          i % 2 == 0 ? -0.5f : 0.5f};
        burst.trigger(voice);
        if (i >= kBurst - Mixer::kMaxVoices) expected.trigger(voice);
    }
    if (burst.activeVoices() != Mixer::kMaxVoices)
        return fail("mixer burst exceeded or underfilled its bounded voice pool");
    std::vector<float> actual(512 * 2), reference(512 * 2);
    burst.render(actual.data(), 512);
    expected.render(reference.data(), 512);
    for (std::size_t i = 0; i < actual.size(); ++i) {
        if (!std::isfinite(actual[i]) || std::fabs(actual[i] - reference[i]) > 1e-6f)
            return fail("mixer burst did not retain the newest voices in arrival order");
    }
    return true;
}

// ── 4. Factory/fallback: makeAudioEngine() never returns null or unstarted ──
bool checkMuteForcesStartedNullEngine() {
    auto engine = makeAudioEngine(AudioEngineConfig{.playbackEnabled = false});
    if (!engine) return fail("makeAudioEngine returned null with playback disabled");
    if (std::string(engine->backendName()) != "null") {
        return fail("disabled playback did not select the null sink");
    }
    // Must be safe to use post-construction (start() already called by the
    // factory) and safe to stop — the caller never null-checks or re-starts.
    engine->submit(PlayRequest{CueId::BoltFire, 0.0f, 1.0f});
    engine->stop();
    engine->stop();  // idempotent per AudioEngine's documented contract
    return true;
}

bool checkUnmutedFallsBackToStartedEngine() {
    // Unmuted still must never return null/unstarted, whether or not a real
    // backend is compiled in or a device is available (this suite compiles
    // MiniaudioEngine.cpp against the miniaudio-absent stub, so this
    // exercises exactly the "backend unavailable -> null sink" leg; a real
    // device's success/failure is covered by a live app run, not this unit).
    auto engine = makeAudioEngine(AudioEngineConfig{.playbackEnabled = true});
    if (!engine) return fail("makeAudioEngine returned null when unmuted");
    const std::string backend = engine->backendName();
    if (backend != "null" && backend != "miniaudio") {
        return fail("unexpected backend name from makeAudioEngine");
    }
    engine->submit(PlayRequest{CueId::DroneDestroyed, -0.5f, 0.8f});
    engine->stop();
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkBuzzsawTellsEmittedAndDeterministic() && ok;
    ok = checkMarksmanChargePrecedesShot() && ok;
    ok = checkKillEmitsCue() && ok;
    ok = checkSpatialization() && ok;
    ok = checkSpatializationFiniteBoundary() && ok;
    ok = checkWellnessBreathVoicesAreGentleDirectionalPairs() && ok;
    ok = checkMovementPromptVoiceIsGentleAndBrief() && ok;
    ok = checkReachFocusVoiceIsGentleAndBrief() && ok;
    ok = checkReachCalibrationVoicesAreQuietAndSemanticallyDistinct() && ok;
    ok = checkSynthRenderBoundedAndTimed() && ok;
    ok = checkHardPan() && ok;
    ok = checkEqualPowerPanAcrossVoiceLifetime() && ok;
    ok = checkMixerBurstRetainsNewestVoices() && ok;
    ok = checkMuteForcesStartedNullEngine() && ok;
    ok = checkUnmutedFallsBackToStartedEngine() && ok;
    if (!ok) return 1;
    std::printf("audio contract ok\n");
    return 0;
}
