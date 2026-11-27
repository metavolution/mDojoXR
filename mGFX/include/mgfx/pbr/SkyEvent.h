#pragma once
//
// mgfx/pbr/SkyEvent.h — transient atmospheric events with a time envelope
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — events as the natural sibling of SkySchedule
// ─────────────────────────────────────────────────────────────────────────────
//
// `SkySchedule` (SkySchedule.h) is the long-running mood: a cyclic or
// clamped vector of keyframes evaluated against a normalized time, used to
// drive the day-night cycle, weather mood, or scripted multi-beat arcs.
// It is the *steady-state* signal.
//
// `SkyEvent` is the open *transient* signal: a single bounded burst with an
// authored fade-in / peak-hold / fade-out envelope, evaluated against an
// event clock `now`. Outside the event window it is a no-op (sentinel-zero
// weight, P1) — composition with any base atmosphere returns the base
// bit-identically.
//
// The two compose orthogonally:
//
//     const Atmosphere base   = daySchedule.sample(timeOfDay);
//     const Atmosphere result = applySkyEvent(base, lightningStrike, now);
//
// `SkyEvent` answers questions a schedule cannot:
//
//   * "what does the sky look like during a single lightning strike?"
//   * "how do we tween the world dark for a 12-second eclipse?"
//   * "drop visibility for a 90-second sandstorm, then recover"
//   * "ramp up a meteor shower's star density for one minute, hold, ramp out"
//
// Each is a localized perturbation of the steady-state mood, not a new
// keyframe in the steady-state schedule. Keeping them in a separate type
// preserves the schedule's clarity (a day cycle should not have a
// "lightning_strike_at_0.83" keyframe).
//
// ─────────────────────────────────────────────────────────────────────────────
// CONTRACT
// ─────────────────────────────────────────────────────────────────────────────
//
// Pure pbr/ layer (P2). Depends on Atmosphere.h + STL only. Trivially
// copyable; pass by value or const-ref. Fully `noexcept`.
//
// Sentinel discipline (P1):
//   * `now` outside `[startTime, startTime + duration(e))`
//                              → applySkyEvent returns `base` bit-identically
//   * `duration(e) == 0`       → applySkyEvent returns `base` bit-identically
//                                 (any positive `now` is already outside)
//   * empty event stream       → applySkyEvents returns `base` bit-identically
//
// Determinism (P11): pure float math, fully noexcept, no globals, no
// PRNG. Reproducible across runs and machines. Composition through
// `blendAtmosphere` inherits the default-construction invariant — an
// event with `peak == Atmosphere{}` applied over `Atmosphere{}` produces
// `Atmosphere{}` at every clock tick.
//
// ─────────────────────────────────────────────────────────────────────────────
// EDUCATIONAL NOTE — why three explicit envelope durations, not a fraction
// ─────────────────────────────────────────────────────────────────────────────
//
// Lightning wants ~50ms ramp-up and ~400ms decay. Eclipses want ~3s ramp
// down, hold for the totality, then ~3s ramp back. Sandstorms want
// minute-long, near-symmetric ramps. A single `peakHold` fraction with a
// symmetric (1-peakHold)/2 in-and-out split cannot express asymmetric
// ramps — and asymmetric ramps are exactly what makes lightning *feel*
// like lightning rather than a slow flash. So the envelope is three
// independent floats: `fadeIn`, `peakHold`, `fadeOut`. Total event
// duration is their sum; the helper `duration(e)` returns it.
//
// `envelopeIn` and `envelopeOut` independently choose the eased shape of
// each ramp. Smoothstep (default) reads as "physical" — a touch of S-curve
// at both ends. Linear reads as "stage" — exact, predictable, the right
// choice when scripting a cutscene against an audio cue. Cosine reads as
// "atmospheric" — slow at the start, fast at the middle, slow at the end.
// `SkyEasing` is shared with `SkySchedule` so authors learn one vocabulary.
//
#include <cstddef>
#include <string>
#include <vector>

#include "Atmosphere.h"
#include "SkySchedule.h"   // SkyEasing — shared easing vocabulary

namespace mgfx::pbr {

// A single bounded transient sky perturbation. Authored at a `startTime`
// on the same clock the caller passes to `applySkyEvent(now)`. The clock
// unit is the caller's — game seconds, parametric [0,1], anything monotone.
//
// Total event window: `[startTime, startTime + fadeIn + peakHold + fadeOut)`.
// Outside the window the event contributes nothing (weight = 0, P1).
struct SkyEvent {
    float       startTime   = 0.0f;
    float       fadeIn      = 0.0f;   // 0 = instant on
    float       peakHold    = 0.0f;   // 0 = triangle (no hold)
    float       fadeOut     = 0.0f;   // 0 = instant off
    Atmosphere  peak        {};       // sky at apex weight
    SkyEasing   envelopeIn  = SkyEasing::Smoothstep;
    SkyEasing   envelopeOut = SkyEasing::Smoothstep;
    std::string name        {};       // debug/preset bookkeeping
};

// Total event window length. Trivial, but pinned as an inline helper so
// host call sites don't repeat the sum and silently drift.
inline float duration(const SkyEvent& e) noexcept {
    return e.fadeIn + e.peakHold + e.fadeOut;
}

// Compute the event "weight" w ∈ [0, 1] at event clock `now`. The
// piecewise structure is:
//
//     before startTime                                      → 0
//     [startTime, startTime + fadeIn)                       → envelopeIn(u)
//     [startTime + fadeIn, startTime + fadeIn + peakHold)   → 1
//     [..., startTime + fadeIn + peakHold + fadeOut)        → 1 - envelopeOut(u)
//     after the window                                      → 0
//
// Degenerate slices (zero-length fadeIn / peakHold / fadeOut) are
// gracefully collapsed: a zero-length slice contributes no time and the
// weight steps cleanly to its boundary value. A fully-zero event
// (duration == 0) returns 0 for every `now` — sentinel discipline.
float skyEventWeight(const SkyEvent& e, float now) noexcept;

// Layer a single transient event over a base atmosphere at event clock
// `now`. The weight from `skyEventWeight` selects between the base and
// the event's peak via `blendAtmosphere(base, e.peak, weight)`.
//
// Outside the event window the weight is zero, so `blendAtmosphere`
// returns the base bit-identically (relies on Atmosphere.h's
// default-construction / parameter-zero invariant).
Atmosphere applySkyEvent(const Atmosphere& base,
                          const SkyEvent&   e,
                          float             now) noexcept;

// Layer a sequence of events over a base atmosphere. Events are folded
// in vector order — for overlapping events, the later vector entry
// layers over the earlier one. Non-overlapping is the common case and
// is order-insensitive in practice.
//
// Empty vector → returns `base` bit-identically (P1).
Atmosphere applySkyEvents(const Atmosphere&             base,
                           const std::vector<SkyEvent>& events,
                           float                         now) noexcept;

// ─── Built-in event factories ─────────────────────────────────────────
//
// Each returns a fully populated `SkyEvent`. The peak atmospheres are
// authored such that composition with a reasonable base (night or day)
// reads as the named effect at apex weight. The envelope shapes
// (fadeIn/peakHold/fadeOut + easing) encode the visual signature of
// the effect — short snap for lightning, long hold for eclipses, etc.
//
// `startTime` and `duration` are the only authoring inputs from the
// caller; the envelope shape is opinionated per effect. Callers who
// need a non-default shape can construct `SkyEvent` directly.

// Lightning strike: very short fadeIn (~3% of total duration), brief
// peakHold (~2%), long fadeOut (~95%). At apex the sky horizon flashes
// to a near-white tint, worldRadiance lifts to 12, stars wash out.
// Authored signature: sharp snap, slow decay — feels like a distant
// strike afterglow. `duration` is the full event window in caller
// time units; a typical lightning event uses duration ≈ 0.5 seconds.
SkyEvent lightningFlashEvent(float startTime, float totalDuration);

// Solar eclipse: long symmetric fadeIn/fadeOut (~30% each) with a
// substantial peakHold (~40%) at totality. Peak atmosphere drops
// worldRadiance to 0.15, deepens horizon to twilight blue, lifts
// star strength so the corona reads against a near-night sky. A
// typical eclipse uses duration ≈ 8 seconds (game time).
SkyEvent solarEclipseEvent(float startTime, float totalDuration);

// Meteor shower: moderate fadeIn (~15%), long peakHold (~70%),
// moderate fadeOut (~15%). Peak lifts starDensity sharply, ramps
// starTwinkleRate to "many transient streaks" feel. Designed to be
// layered over a night schedule (no daylight component in the peak).
// Typical duration: 30–120 seconds.
SkyEvent meteorShowerEvent(float startTime, float totalDuration);

// Sandstorm: long fadeIn (~25%), substantial peakHold (~50%),
// long fadeOut (~25%). Peak flattens horizon/zenith/ground toward a
// dusty orange-ochre, drops worldRadiance to 0.6, kills celestial
// augments. Designed to be layered over a day schedule (the daytime
// orange ochre is the signature). Typical duration: 60–300 seconds.
SkyEvent sandstormEvent(float startTime, float totalDuration);

}  // namespace mgfx::pbr
