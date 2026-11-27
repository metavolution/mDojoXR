#pragma once

// CueAudio — place a gameplay cue in the stereo field relative to the listener.
//
// This is the "spatialised" in the §3.2 attack tell: a rev from the player's
// right should arrive louder on the right, a distant shot should be quieter.
// It is deliberately a *stereo pan + distance* model, not full HRTF — honest for
// headphones/desktop and a clean seam for a future Quest/Oboe backend to swap in
// real 3D panning behind the same `PlayRequest`.
//
// Geometry (world axes; the dojo faces −Z, so +X is the player's right):
//
//   d      = cue.position − listener
//   pan    = clamp(d.x / |d_horizontal|)   → sine of azimuth, −1 left … +1 right
//   gain   = voiceGain · (1 − dist/kMaxAudibleDistance)   (linear roll-off)
//
// Front/back are indistinguishable by pan alone (both give pan≈0) — an accepted
// limitation of two-channel panning, resolved later by HRTF, not here.
//
// Backend-free: pure maths over glm + the cue/voice data, unit-testable headless.

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "audio/Synth.h"
#include "gameplay/PresentationCue.h"

namespace mdojo::audio {

// A spatialised, ready-to-mix sound: which cue (→ timbre via the SoundBank) and
// where it sits in the stereo field. The engine turns this into a Voice.
struct PlayRequest {
    CueId id;
    float pan  = 0.0f;  // −1 left … +1 right
    float gain = 1.0f;  // 0 (inaudible) … 1 (full), multiplies the voice gain
};

// Beyond this distance a cue is inaudible; within it, gain rolls off linearly.
inline constexpr float kMaxAudibleDistance = 9.0f;

inline PlayRequest spatializeCue(const PresentationCue& cue,
                                 const glm::vec3& listener,
                                 const glm::quat& listenerRotation) {
    const glm::vec3 worldDelta = cue.position - listener;
    const auto finiteVector = [](const glm::vec3& v) noexcept {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    // Even individually finite positions can overflow during subtraction.
    // A silent request preserves the cue identity without sending NaNs to the
    // mixer or changing the authoritative gameplay event.
    if (!finiteVector(worldDelta)) return {cue.id, 0.0f, 0.0f};

    // Pan in *listener-local* space. In XR this means turning the head changes
    // left/right placement immediately without changing gameplay/world truth.
    // Distance remains world-space and therefore orientation-independent.
    glm::quat q = listenerRotation;
    const float qLength2 = glm::dot(q, q);
    if (!std::isfinite(qLength2) || qLength2 <= 1.0e-8f) {
        q = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    } else {
        q = glm::normalize(q);
    }
    const glm::vec3 localDelta = glm::inverse(q) * worldDelta;
    if (!finiteVector(localDelta)) return {cue.id, 0.0f, 0.0f};

    const float horiz = std::sqrt(
        localDelta.x * localDelta.x + localDelta.z * localDelta.z);
    const float pan = horiz > 1.0e-4f
        ? std::clamp(localDelta.x / horiz, -1.0f, 1.0f)
        : 0.0f;

    const float dist = glm::length(worldDelta);
    const float falloff = std::clamp(
        1.0f - dist / kMaxAudibleDistance, 0.0f, 1.0f);

    if (!std::isfinite(pan) || !std::isfinite(falloff))
        return {cue.id, 0.0f, 0.0f};
    return {cue.id, pan, falloff};
}

// Compatibility path for fixed-orientation desktop callers/contracts.
inline PlayRequest spatializeCue(const PresentationCue& cue, const glm::vec3& listener) {
    return spatializeCue(cue, listener, glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
}

// Convenience: fold a cue straight into a triggerable Voice (SoundBank timbre +
// spatialised pan/gain). The engine calls this on its audio thread.
inline Voice voiceForRequest(const PlayRequest& req) {
    Voice v = voiceForCue(req.id);
    v.pan   = req.pan;
    v.gain *= req.gain;
    return v;
}

}  // namespace mdojo::audio
