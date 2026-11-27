#pragma once

// SpatialCoachingIntent — one bounded presentation decision for world-space
// coaching after an authoritative session step has completed.
//
// MovementCoverage and ReachCoverage own the analytics facts. Basic/campaign/
// wellness systems expose those facts through SessionReadView. This projection
// decides only which *single* world-space coaching channel deserves attention
// on the current presentation step so renderer helpers cannot independently
// turn one prompt into competing cues.
//
// The value deliberately contains no mesh/material/UI coordinates and cannot
// affect gameplay, scoring, target policy, tracking, recording, or persistence.

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "session/SessionReadView.h"
#include "render/MovementCoachingPolicy.h"

namespace mdojo {

enum class SpatialCoachingCue : std::uint8_t {
    None,
    TargetReach,   // target tint identifies the existing reach-prompt companion
    OffHandGuard,  // head-relative guard station for an idle/passive off hand
    OffHandMotion, // emphasize the tracked off hand for bilateral-motion coaching
    SmoothArc,     // emphasize the already-rendered saber path for smoothness coaching
    ReachFocus,    // quiet least-trained reach-cell beacon when no immediate prompt exists
};

struct SpatialCoachingIntent {
    SpatialCoachingCue cue = SpatialCoachingCue::None;
    MovementPromptId prompt = MovementPromptId::None;
    // Bounded presentation intensity. Immediate prompts are fully admitted;
    // the quieter reach-map cue inherits its analytics confidence.
    float strength01 = 0.0f;

    [[nodiscard]] bool active() const noexcept {
        return cue != SpatialCoachingCue::None;
    }
};

// Only target-reach coaching may tint the practice target. Other cues retain
// their original prompt for their own presentation channel.
[[nodiscard]] inline MovementPromptId targetReachCoachingPrompt(
    const SpatialCoachingIntent& intent) noexcept {
    return intent.cue == SpatialCoachingCue::TargetReach
        ? intent.prompt : MovementPromptId::None;
}

[[nodiscard]] inline SpatialCoachingIntent composeSpatialCoachingIntent(
    const SessionReadView& session) noexcept {
    SpatialCoachingIntent intent;
    intent.prompt = session.movementPrompt;

    if (!movementCoachingAllowed(session)) return intent;

    // Immediate corrective prompts own the world-coaching attention budget.
    // Classify by the physical action being requested rather than blindly
    // tinting the practice target for every prompt type.
    switch (session.movementPrompt) {
        case MovementPromptId::ReachOverhead:
        case MovementPromptId::ReachLow:
        case MovementPromptId::ReachSideways:
        case MovementPromptId::ReachCrossBody:
            intent.cue = SpatialCoachingCue::TargetReach;
            intent.strength01 = 1.0f;
            return intent;
        case MovementPromptId::OffHandPassive:
            intent.cue = SpatialCoachingCue::OffHandGuard;
            intent.strength01 = 1.0f;
            return intent;
        case MovementPromptId::HandAsymmetry:
            intent.cue = SpatialCoachingCue::OffHandMotion;
            intent.strength01 = 1.0f;
            return intent;
        case MovementPromptId::JerkyMotion:
            intent.cue = SpatialCoachingCue::SmoothArc;
            intent.strength01 = 1.0f;
            return intent;
        case MovementPromptId::None:
            break;
    }

    // ReachCoverage's cold-cell suggestion is intentionally quieter than an
    // immediate corrective prompt. Keep the same conservative confidence gate
    // previously used by the world beacon, but make admission explicit here.
    constexpr float kMinReachFocusConfidence = 0.25f;
    if (session.reachFocus.valid &&
        std::isfinite(session.reachFocus.confidence) &&
        session.reachFocus.confidence >= kMinReachFocusConfidence) {
        intent.cue = SpatialCoachingCue::ReachFocus;
        intent.strength01 = std::clamp(session.reachFocus.confidence, 0.0f, 1.0f);
    }
    return intent;
}

}  // namespace mdojo
