#pragma once
//
// mgfx/pbr/TimelineDriver.h — generic accumulator/sampler for N-keyframe timelines
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — what this solves
// ─────────────────────────────────────────────────────────────────────────────
//
// Every Engine timeline driver (SkySchedule, LightRigTimeline, MaterialTimeline,
// …) follows the same three-step lifecycle:
//
//   install(timeline, cycleSeconds)  — store + sample t=0 to warm-up
//   advance(dt)                      — fmod-wrap, sample, push to GPU
//   clear()                          — detach; live value stays intact
//
// Without a shared abstraction each driver is an independent block of ~20 LOC
// in Engine.cpp and three private members in Engine.h.  Adding a fourth driver
// would triple the copy-paste.  TimelineDriver<T> captures the pattern once.
//
// ─────────────────────────────────────────────────────────────────────────────
// REQUIREMENTS ON T (timeline type)
// ─────────────────────────────────────────────────────────────────────────────
//
//   T::sample(float t)  → Sample        // evaluate at parametric time t
//   T::cycleSpan()      → float         // parametric extent of one cycle
//
// Satisfied by: SkySchedule, LightRigTimeline, MaterialTimeline, LightTimeline,
//               LightRigTimeline, and any future N-keyframe schedule type.
//
// ─────────────────────────────────────────────────────────────────────────────
// SINK — caller-owned, passed per-call
// ─────────────────────────────────────────────────────────────────────────────
//
// The sink is a callable `(Sample) -> void` that routes the sampled value to
// its GPU-upload path (e.g. engine.setAtmosphere, engine.setLights).
//
// It is passed at call-time rather than stored, so TimelineDriver carries no
// back-reference to the Engine and remains a plain copyable data object.
// Engine private members stay trivially destructible and layout-predictable.
//
// ─────────────────────────────────────────────────────────────────────────────
// PRECISION — fmod-in-place wrapping
// ─────────────────────────────────────────────────────────────────────────────
//
// accum_ is fmod-wrapped on every advance() call to stay in [0, cycleSeconds_).
//
// Without wrapping, at session hour 3 on a 120-second cycle the accumulator
// reaches ~10 800.  IEEE 754 single precision has ~7 significant digits, so
// the sub-second sub-cycle precision falls to ~(10800/120)^-1 ≈ 0.01 s — the
// smooth easing curves visibly quantise.  Wrapping costs one fmod per frame.
//
// ─────────────────────────────────────────────────────────────────────────────

#include <cmath>
#include <optional>
#include <type_traits>
#include <utility>

namespace mgfx::pbr {

template <typename T>
class TimelineDriver {
public:
    // Returns true when a timeline is installed (same semantics as optional).
    explicit operator bool() const noexcept { return timeline_.has_value(); }

    // Install a timeline and begin driving it.
    //
    // Immediately samples t=0 and delivers to `sink` so the first frame is
    // never stale — the GPU UBO holds a valid value before runFrame is called.
    //
    // `cycleSeconds` is the real-time duration of one full cycle. Non-finite,
    // zero or negative values fall back to 86 400 s (24 h).
    //
    // The accumulator resets to 0 after a successful warm-up. A failed sample
    // or sink preserves the prior timeline, cycle and phase. The sink remains
    // responsible for its own publication/rollback on failure.
    template <typename Sink>
    void install(T timeline, float cycleSeconds, Sink&& sink) {
        // Publication must not be followed by a throwing driver commit. The
        // existing vector-backed schedules move and swap without allocation.
        static_assert(std::is_nothrow_move_constructible_v<T> &&
                      std::is_nothrow_swappable_v<T> &&
                      std::is_nothrow_destructible_v<T>,
                      "TimelineDriver installation requires nothrow move, swap and destruction");
        std::optional<T> candidate(std::in_place, std::move(timeline));
        const float candidateCycle = std::isfinite(cycleSeconds) && cycleSeconds > 0.0f
            ? cycleSeconds : 86400.0f;
        std::forward<Sink>(sink)(candidate->sample(0.0f));
        timeline_.swap(candidate);
        cycleSeconds_ = candidateCycle;
        accum_ = 0.0f;
    }

    // Detach the timeline.
    //
    // The sink's last-delivered value remains live in whatever output the
    // caller bound it to (atmosphere, lights, material) until the caller
    // installs a new timeline or updates the output manually.
    void clear() noexcept { timeline_.reset(); }

    // Advance by `dt` seconds.
    //
    // 1. Calculates the wrapped candidate phase (see precision note above).
    // 2. Converts to the timeline's parametric range via cycleSpan().
    // 3. Calls timeline.sample(tNorm) to get a blended snapshot.
    // 4. Delivers to `sink`.
    //
    // No-op if no timeline is installed or dt is non-finite. Sampling or
    // publication can throw; retain the previous phase so a caller can retry.
    template <typename Sink>
    void advance(float dt, Sink&& sink) {
        if (!timeline_ || !std::isfinite(dt)) return;
        const float span = timeline_->cycleSpan();
        if (!std::isfinite(span) || span <= 0.0f) return;
        // Keep the existing float path for ordinary frames. A wider sum is
        // needed only when two finite float operands overflow on addition.
        const float sum = accum_ + dt;
        float next = std::isfinite(sum)
            ? std::fmod(sum, cycleSeconds_)
            : static_cast<float>(std::fmod(static_cast<double>(accum_) +
                                           static_cast<double>(dt),
                                           static_cast<double>(cycleSeconds_)));
        if (next < 0.0f) next += cycleSeconds_;
        // Floating-point rounding can land exactly at the end of the cycle.
        if (next >= cycleSeconds_) next = 0.0f;
        const float tNorm = (next / cycleSeconds_) * span;
        std::forward<Sink>(sink)(timeline_->sample(tNorm));
        accum_ = next;
    }

private:
    std::optional<T> timeline_{};
    float            cycleSeconds_ = 86400.0f;
    float            accum_        = 0.0f;
};

}  // namespace mgfx::pbr
