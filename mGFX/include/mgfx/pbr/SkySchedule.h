#pragma once
//
// mgfx/pbr/SkySchedule.h — flexible N-keyframe atmosphere schedule
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — why a schedule on top of TimeOfDayConfig
// ─────────────────────────────────────────────────────────────────────────────
//
// `TimeOfDayConfig` (TimeOfDay.h) is a fixed 4-keyframe day model
// (midnight / dawn / noon / dusk). It is opinionated and earth-shaped, and
// its determinism contract feeds straight into the IBL bake fingerprint.
//
// `SkySchedule` is the *open* counterpart: an authored vector of N keyframes
// at arbitrary parametric times in [0, 1] (or any monotone-increasing
// scalar — the schedule does not pin a unit). It exists for the cases the
// 4-keyframe earth model cannot express:
//
//   * narrative cutscenes — sky beats that aren't tied to a 24-hour clock
//   * weather mood layers — dawn → overcast-mid-morning → late-afternoon
//   * exotic worlds        — three suns, a binary system, a moon-only sky
//   * authoring iteration  — a tester adds a "golden hour" keyframe between
//                             dawn and noon without rewriting the type
//
// `SkySchedule` does NOT replace `TimeOfDayConfig`; it complements it.
// Both produce an `Atmosphere` snapshot per call, which means either drives
// `Engine::setAtmosphere` and the IBL bake the same way.
//
// ─────────────────────────────────────────────────────────────────────────────
// CONTRACT
// ─────────────────────────────────────────────────────────────────────────────
//
// Pure pbr/ layer (P2). Depends on Atmosphere.h + STL only. No Vulkan, no
// engine, no scene graph. Trivially copyable; pass by value or const-ref.
//
// Sentinel discipline (P1):
//   * empty schedule         → sample(t) returns Atmosphere{}
//   * any-keyframe schedule  → sample at exact keyframe time returns that
//                              keyframe's atmosphere bit-identically
//   * all-default atmospheres → sample(t) is bit-identical Atmosphere{}
//                                for every t (rides on blendAtmosphere's
//                                default-construction invariant)
//
// Determinism (P11): pure float math, fully noexcept, no globals, no
// PRNG. Reproducible across runs and machines.
//
// ─────────────────────────────────────────────────────────────────────────────
// EDUCATIONAL NOTE — easing choice and loop policy
// ─────────────────────────────────────────────────────────────────────────────
//
// Per-segment easing is authored — different transitions feel right with
// different shapes:
//
//   Linear      — useful for unit tests and "I want the math obvious"
//                  authoring; the sky rarely looks great with linear though.
//   Cosine      — TimeOfDayConfig's choice; C¹ between segments, monotone
//                  within each. Default for new schedules — matches the
//                  feel of the 4-keyframe earth model.
//   Smoothstep  — t·t·(3 - 2t). Slightly faster ramp at the boundaries,
//                  flatter at the segment midpoint. Good for sunrise/sunset
//                  beats where you want the colour to "snap" toward the
//                  next keyframe and then rest there before the next
//                  transition starts.
//
// Loop policy:
//   Cyclic      — sample(t) wraps t into [0, 1) (or the schedule's authored
//                  span); the last keyframe's atmosphere blends back into
//                  the first via the `cycleSpan` parameter (default 1.0).
//                  Right for day-night.
//   Clamp       — sample(t) at t < first keyframe time returns the first
//                  atmosphere verbatim; at t > last returns the last. Right
//                  for cutscenes — the sky settles after the last beat.
//
// ─────────────────────────────────────────────────────────────────────────────
// COMPOSITION — mood layering without keyframe explosion
// ─────────────────────────────────────────────────────────────────────────────
//
// `blendSchedules(base, modifier, t, weight)` evaluates both schedules at
// `t` and lerps the resulting atmospheres by `weight ∈ [0,1]`. This is the
// composable-mood pattern: a `base` schedule defines the overall day arc,
// a `modifier` schedule paints a weather/event overlay, and a single
// `weight` slider drives how strong the overlay is. No keyframe merge,
// no combinatorial blow-up.
//
#include <cstddef>
#include <string>
#include <vector>

#include "Atmosphere.h"

namespace mgfx::pbr {

enum class SkyEasing : std::uint8_t {
    Linear     = 0,   // u = t
    Cosine     = 1,   // u = 0.5 - 0.5*cos(π·t)   — default; matches TimeOfDayConfig
    Smoothstep = 2,   // u = t·t·(3 - 2·t)
};

// ─── Shared easing primitive ──────────────────────────────────────────────
//
// Map a local-segment parameter `u ∈ [0, 1]` to an eased parameter under
// the chosen curve. Inputs outside [0, 1] saturate to the nearest endpoint
// — out-of-range values are an authoring/numeric-drift concern, not an
// error to assert on.
//
// The three curves, in increasing C¹-smoothness:
//
//   Linear      f(u) = u
//                Derivative 1 everywhere; *not* C¹ across segment joins
//                (slope discontinuity at every keyframe). Right for unit
//                tests where you want the eased value to equal the local
//                ratio exactly, and for stage-style scripting against
//                external cues.
//
//   Cosine      f(u) = ½(1 − cos(π·u))
//                Derivative 0 at both endpoints (zero ingress + egress
//                velocity); C¹ across segment joins iff neighbouring
//                segments also use cosine. The "atmospheric" feel — slow
//                start, fast middle, slow end. Default for SkySchedule.
//
//   Smoothstep  f(u) = u²(3 − 2u)            (the GLSL/Hermite classic)
//                Derivative 0 at both endpoints, but lower curvature than
//                cosine; the velocity ramps up faster and plateaus longer.
//                Reads as "snap toward next keyframe, then rest" — right
//                for sunrise / sunset beats and for envelope fade-ins
//                where you want the apex to feel decisive.
//
// All three satisfy f(0) = 0 and f(1) = 1, so chaining them across
// segments preserves the keyframe-equality invariants of `SkySchedule`
// and the apex-equality invariant of `SkyEvent`.
//
// Pure, noexcept, branch-on-enum (the compiler typically reduces this to
// a small jump table; the body itself is a handful of FLOPs).
float easeCurve(float u, SkyEasing e) noexcept;

enum class SkyLoopMode : std::uint8_t {
    Cyclic = 0,       // wraps modulo cycleSpan; last → first via wrap segment
    Clamp  = 1,       // saturates to first/last keyframe outside authored span
};

// One keyframe = a parametric time + a complete Atmosphere snapshot + an
// optional name (debug/preset bookkeeping; never read by sample()).
//
// `easeIn` is the shape of the *incoming* segment — the segment that ends
// at this keyframe. The first keyframe's `easeIn` is unused. Authoring
// per-keyframe (rather than per-segment with a separate vector) means
// inserting a new keyframe between two existing ones is a single call
// instead of a paired-vector dance.
struct SkyKeyframe {
    float       time     = 0.0f;
    Atmosphere  atmosphere{};
    SkyEasing   easeIn   = SkyEasing::Cosine;
    std::string name{};
};

class SkySchedule {
public:
    SkySchedule() = default;

    // Append a keyframe. Maintains the sort-by-time invariant via insert at
    // upper_bound. Late insertions in the middle are O(N) but N is small in
    // practice (a day rarely needs more than ~12 beats).
    void add(float time, const Atmosphere& a,
             SkyEasing easeIn = SkyEasing::Cosine, std::string name = {});

    // Bulk replace; preserves invariants by sorting on entry.
    void setKeyframes(std::vector<SkyKeyframe> ks);

    void clear() noexcept { keyframes_.clear(); }

    // Loop policy + cycle span. cycleSpan is only consulted when loopMode is
    // Cyclic. The default 1.0 matches "t is a normalized [0,1] day fraction"
    // — the most common case and the one that aligns with TimeOfDayConfig.
    void          setLoopMode(SkyLoopMode m) noexcept { loopMode_ = m; }
    SkyLoopMode   loopMode()      const noexcept { return loopMode_; }
    void          setCycleSpan(float s) noexcept { cycleSpan_ = s > 0.0f ? s : 1.0f; }
    float         cycleSpan()    const noexcept { return cycleSpan_; }

    // Sample the schedule at parametric time t. Behaviour:
    //   * empty                       → Atmosphere{}
    //   * single keyframe             → that atmosphere verbatim
    //   * exact keyframe match        → that atmosphere verbatim
    //   * generic interior            → blendAtmosphere(prev, next, eased(u))
    //   * loopMode == Cyclic          → wrap-segment (last → first) is treated
    //                                    just like an interior segment
    //   * loopMode == Clamp           → return first/last for outside-span t
    Atmosphere sample(float t) const noexcept;

    // Convenience accessors.
    std::size_t size()   const noexcept { return keyframes_.size(); }
    bool        empty()  const noexcept { return keyframes_.empty(); }
    const std::vector<SkyKeyframe>& keyframes() const noexcept { return keyframes_; }

private:
    std::vector<SkyKeyframe> keyframes_{};
    SkyLoopMode              loopMode_  = SkyLoopMode::Cyclic;
    float                    cycleSpan_ = 1.0f;
};

// ─── Composition ──────────────────────────────────────────────────────────
// Sample two schedules at `t` and lerp the outputs by `weight`. Pure and
// noexcept. Useful for layering a weather/event modifier over a base day
// cycle without merging keyframes:
//
//   const auto base     = pbr::earthDayCycle();
//   const auto overcast = pbr::overcastModifier();
//   const float storm   = currentStormStrength;     // [0..1]
//   engine.setAtmosphere(pbr::blendSchedules(base, overcast, t, storm));
//
// `weight` is saturated to [0,1] internally. With weight = 0 the result is
// `base.sample(t)` exactly; with weight = 1 it is `modifier.sample(t)`.
// The default-construction invariant survives composition: lerping
// Atmosphere{} with Atmosphere{} at any weight is bit-identical Atmosphere{}.
Atmosphere blendSchedules(const SkySchedule& base,
                           const SkySchedule& modifier,
                           float              t,
                           float              weight) noexcept;

// ─── Built-in presets ─────────────────────────────────────────────────────
//
// Each returns a fully populated `SkySchedule`. Authored as keyframes that
// land on aesthetically meaningful times so a debugger inspecting `t` and
// the named keyframes is self-documenting.

// Earth-like 24-hour day. 8 keyframes at perceptually meaningful beats
// (midnight, pre-dawn, sunrise, golden_hour, noon, late_afternoon, sunset,
// twilight) on a [0,1] cyclic span. Strict superset of `TimeOfDayConfig`'s
// expressive range — `TimeOfDayConfig`'s 4 keyframes are a coarse-grained
// projection of this 8-keyframe schedule onto t = {0.00, 0.25, 0.50, 0.75}.
SkySchedule earthDayCycle();

// "Blood moon" night — a single dramatic mood for a cyclic cutscene loop.
// Keyframes paint a deep-red horizon, dim galactic core, and a slow pulse
// of star brightness driven by `pulse`. Designed to be sampled with a slow
// `t` (game-minute period) so the sky breathes between beats.
SkySchedule bloodMoonNight();

// "Aurora night" — clear-sky cyclic preset that rotates the aurora curtain
// strength and tint over a long cycle. Stars on, galactic band on,
// `worldRadiance` low so HDR auto-exposure lifts the curtain into view.
SkySchedule auroraNight();

// "Polar day" — a high-latitude summer cycle where the sun never fully
// sets. Midnight remains bright enough for outdoor readability, stars stay
// off, and the horizon spends a long portion of the cycle in warm low-angle
// light. Intended for arctic / alpine / expedition scenes that need a
// legible "all day" outdoor sky without dropping into night.
SkySchedule polarDayCycle();

// "Overcast modifier" — built to be composed via `blendSchedules` over
// `earthDayCycle`. Flattens tints toward grey, drops worldRadiance, kills
// stars/aurora/galaxy. At weight=1 it produces a featureless overcast sky;
// at weight=0 it is invisible. Cyclic span = 1.0 so it composes pointwise
// with `earthDayCycle`.
SkySchedule overcastModifier();

// "Storm front modifier" — heavier than overcast. Built for pointwise
// composition over an existing base cycle via `blendSchedules`. Pushes the
// sky toward a green-grey thunderhead palette, lowers world radiance, raises
// vignette, and clears celestial augments. At weight=1 it reads as a
// pre-storm wall of cloud rather than a neutral overcast.
SkySchedule stormFrontModifier();

}  // namespace mgfx::pbr
