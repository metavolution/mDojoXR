#pragma once

// Immutable provenance for how one TrackingPipeline was admitted at launch.
//
// These values belong to the tracking boundary, not to CLI/session evidence
// policy. They are frozen after source selection so terminal review cannot
// reconstruct tracking provenance from raw options or from mutable live state.
// Per-frame source changes remain the responsibility of TrackingSourceContinuity.

#include "tracking/TrackingFrame.h"

namespace mdojo {

enum class TrackingStartupSource {
    Replay,
    LiveXrWithMockSaberFallback,
    LiveXrWithMockGuardFallback,
    LiveXrWithDesktopFallback,
    Desktop,
    MockSaber,
    MockGuard,
};

// Pure source-selection snapshot used while the pipeline is being composed.
// Keeping precedence independent of OpenXR/runtime objects makes the launch
// decision easy to reason about and keeps mutable source health out of the
// persisted startup identity.
struct TrackingStartupState {
    bool replaying = false;
    bool xrLive = false;
    bool desktopSourceAvailable = false;
    bool mockGuardDrill = false;
};

[[nodiscard]] constexpr TrackingStartupSource resolveTrackingStartupSource(
    TrackingStartupState state) noexcept {
    if (state.replaying) return TrackingStartupSource::Replay;
    if (state.xrLive) {
        if (state.desktopSourceAvailable) {
            return TrackingStartupSource::LiveXrWithDesktopFallback;
        }
        return state.mockGuardDrill
            ? TrackingStartupSource::LiveXrWithMockGuardFallback
            : TrackingStartupSource::LiveXrWithMockSaberFallback;
    }
    if (state.desktopSourceAvailable) return TrackingStartupSource::Desktop;
    return state.mockGuardDrill ? TrackingStartupSource::MockGuard
                                : TrackingStartupSource::MockSaber;
}

[[nodiscard]] inline const char* trackingStartupSourceName(
    TrackingStartupSource source) noexcept {
    switch (source) {
        case TrackingStartupSource::Replay: return "replay";
        case TrackingStartupSource::LiveXrWithMockSaberFallback:
            return "live-xr-primary/mock-saber-fallback";
        case TrackingStartupSource::LiveXrWithMockGuardFallback:
            return "live-xr-primary/mock-guard-fallback";
        case TrackingStartupSource::LiveXrWithDesktopFallback:
            return "live-xr-primary/desktop-fallback";
        case TrackingStartupSource::Desktop: return "desktop";
        case TrackingStartupSource::MockSaber: return "mock-saber";
        case TrackingStartupSource::MockGuard: return "mock-guard";
    }
    return "unknown";
}

struct TrackingLaunchFacts {
    TrackingStartupSource startupSource = TrackingStartupSource::MockSaber;

    // Sanitized value actually admitted by BodyCalibration at pipeline
    // construction. Zero means no explicit user-measured live denominator.
    float liveReachReferenceStartupM = 0.0f;

    // Launch diagnostics describe configured acquisition behavior. They are
    // review provenance only; canonical frames remain the authority for what
    // source/calibration data actually arrived on each accepted sample.
    bool guidedReachCalibrationEnabled = false;
    bool mockControllerDropout = false;
    bool mockHeadsetDropout = false;
};

// Per-frame source precedence is deliberately separate from the immutable
// launch description. A live XR session can temporarily yield no sample, in
// which case desktop or mock fallback may supply this one canonical frame.
[[nodiscard]] constexpr TrackingSourceKind resolveLiveCaptureSource(
    bool liveXrSampleAvailable,
    bool desktopSourceAvailable,
    bool mockGuardDrill) noexcept {
    if (liveXrSampleAvailable) return TrackingSourceKind::LiveXR;
    if (desktopSourceAvailable) return TrackingSourceKind::Desktop;
    return mockGuardDrill ? TrackingSourceKind::MockGuardDrill
                          : TrackingSourceKind::MockSaber;
}

}  // namespace mdojo
