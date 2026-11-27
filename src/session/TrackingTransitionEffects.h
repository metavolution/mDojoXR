#pragma once

// One accepted tracking pose-continuity break has two deliberate consumers: domain
// pose-delta interpretation must re-anchor, and renderer-owned motion history
// must reset. Source/acquisition changes and replay wraps share these effects;
// the session retains the typed cause for navigation policy. This value names
// that shared meaning without granting it access to source selection,
// canonical frames, recording, playback cursor state, or scoring.

namespace mdojo {

struct TrackingTransitionEffects {
    bool reanchorKinematicHistory = false;
    bool resetPresentationHistory = false;
};

[[nodiscard]] constexpr TrackingTransitionEffects resolveTrackingTransitionEffects(
    bool breaksPoseContinuity) noexcept {
    return {
        .reanchorKinematicHistory = breaksPoseContinuity,
        .resetPresentationHistory = breaksPoseContinuity,
    };
}

}  // namespace mdojo
