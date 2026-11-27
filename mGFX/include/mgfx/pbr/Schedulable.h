#pragma once
//
// mgfx/pbr/Schedulable.h — type-erased schedule wrapper for N-keyframe timelines
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — what problem this solves
// ─────────────────────────────────────────────────────────────────────────────
//
// Every concrete schedule type (SkySchedule, MaterialTimeline, CameraSchedule,
// LightRigTimeline) is a *pure value type*: it knows how to interpolate
// keyframes given a parametric `t`, but it owns no clock and advances no state.
//
// TimelineDriver<T> wraps one schedule type with a clock, an accumulator, and
// a typed sink — but it exposes the concrete type `T` in its signature.
//
// When an application manages several simultaneous animated objects it either:
//   a) Keeps one typed TimelineDriver<X> per object (type-visible boilerplate).
//   b) Wants a homogeneous collection it can tick in one loop line.
//
// `ISchedulable` / `Schedule<T>` provide (b) while keeping (a) available.
// The pattern is the same as `std::function` vs typed callable: the template
// captures the type at construction; the base-class interface erases it.
//
// ─────────────────────────────────────────────────────────────────────────────
// USAGE PATTERNS
// ─────────────────────────────────────────────────────────────────────────────
//
// Pattern 1 — homogeneous collection of mixed schedule types:
//
//   std::vector<std::unique_ptr<pbr::ISchedulable>> schedules;
//
//   schedules.push_back(pbr::makeSchedule<pbr::SkySchedule>(
//       dayCycle, kSecondsPerDay,
//       [&engine](const pbr::Atmosphere& a) { engine.setAtmosphere(a); }));
//
//   schedules.push_back(pbr::makeSchedule<pbr::MaterialTimeline>(
//       forgeAnim, 10.0f,
//       [&forgeMaterial](const pbr::Material& m) { forgeMaterial = m; }));
//
//   schedules.push_back(pbr::makeSchedule<pbr::CameraSchedule>(
//       orbitPath, orbitSeconds,
//       [&cam](const pbr::CameraPose& p) { cam = p; }));
//
//   // Per-frame tick — one line drives all timelines:
//   for (auto& s : schedules) s->tick(dt);
//
// Pattern 2 — single typed Schedule<T> for one animated object:
//
//   pbr::Schedule<pbr::MaterialTimeline> forge(
//       forgeAnim, 10.0f,
//       [&forgeMaterial](const pbr::Material& m) { forgeMaterial = m; });
//   forge.tick(dt);
//   // No collection needed; the concrete type is still visible to the caller.
//
// ─────────────────────────────────────────────────────────────────────────────
// REQUIREMENTS ON T (timeline type)
// ─────────────────────────────────────────────────────────────────────────────
//
//   T::sample(float t)   → Sample    // evaluate at parametric time t
//   T::cycleSpan()       → float     // total parametric span of one cycle
//
// Satisfied by: SkySchedule, MaterialTimeline, CameraSchedule,
//               LightRigTimeline, and any future N-keyframe schedule.
//
// ─────────────────────────────────────────────────────────────────────────────
// SINK — caller-owned, captured at construction
// ─────────────────────────────────────────────────────────────────────────────
//
// The sink is a `std::function<void(const Sample&)>` stored inside Schedule<T>.
// Keep sinks directed at caller-owned value state; immutable GPU resources should be
// republished through their owning generation instead of mutated through a shared handle.
// It is called on every tick() with the newly sampled value.
//
// Storing as std::function (not a template Sink) gives the type-erasure that
// lets Schedule<T> implement ISchedulable. The std::function overhead is a
// one-time allocation at install time, not per-frame — tick() calls the stored
// function directly, which for small captured lambdas typically hits the SBO
// path (no heap dereference).
//
// ─────────────────────────────────────────────────────────────────────────────
// PRECISION — fmod-wrapped accumulator (TimelineDriver)
// ─────────────────────────────────────────────────────────────────────────────
//
// Schedule<T> delegates accumulation to TimelineDriver<T>. The driver wraps
// its accumulator via fmod on every tick to prevent single-precision drift at
// long sessions. See TimelineDriver.h for the full rationale.
//
#include <functional>
#include <memory>
#include <utility>

#include "TimelineDriver.h"

namespace mgfx::pbr {

// ─────────────────────────────────────────────────────────────────────────────
// ISchedulable — type-erased interface
// ─────────────────────────────────────────────────────────────────────────────
//
// Virtual base; Schedule<T> is the only concrete derived class in this header.
// Users may derive further to implement custom scheduling logic (cue-triggered,
// event-driven, networked sync) while remaining compatible with homogeneous
// collections.
//
class ISchedulable {
public:
    virtual ~ISchedulable() = default;

    // Advance the schedule accumulator by `dt` seconds and deliver the
    // sampled value to the sink. No-op if no timeline is installed.
    virtual void tick(float dt) = 0;

    // Detach the timeline. The sink's last-delivered value remains live
    // in whatever system it was routed to; calling tick() after clear()
    // is a no-op until re-installed.
    virtual void clear() noexcept = 0;

    // True while a timeline is installed (same semantics as optional).
    virtual bool isInstalled() const noexcept = 0;
};

// ─────────────────────────────────────────────────────────────────────────────
// Schedule<T> — concrete type-erased wrapper around TimelineDriver<T>
// ─────────────────────────────────────────────────────────────────────────────
//
// `Sample` is deduced as the return type of T::sample(float). The sink is
// stored as std::function<void(const Sample&)> so the type is erased at the
// Schedule level, allowing ISchedulable* to express it without knowing T.
//
template <typename T>
class Schedule final : public ISchedulable {
public:
    // The concrete sample type — what T::sample() returns.
    using Sample = decltype(std::declval<const T&>().sample(0.0f));

    // Construct and immediately warm-up: installs the timeline, delivers
    // the t=0 sample to `sink` so the first frame is never stale.
    //
    // `cycleSeconds` is the real-time duration of one full cycle.
    // Zero/negative falls back to 86 400 s (24 h) — same policy as TimelineDriver.
    Schedule(T timeline, float cycleSeconds, std::function<void(const Sample&)> sink)
        : sink_(std::move(sink))
    {
        driver_.install(std::move(timeline), cycleSeconds,
            [this](const Sample& s) { sink_(s); });
    }

    // Advance by `dt` seconds — wraps the accumulator, samples T, calls sink.
    void tick(float dt) override {
        driver_.advance(dt, [this](const Sample& s) { sink_(s); });
    }

    void clear() noexcept override { driver_.clear(); }
    bool isInstalled() const noexcept override { return static_cast<bool>(driver_); }

    // Access the underlying typed driver for direct inspection or reset.
    // Prefer tick/clear through ISchedulable for normal use.
          TimelineDriver<T>& driver()       noexcept { return driver_; }
    const TimelineDriver<T>& driver() const noexcept { return driver_; }

private:
    TimelineDriver<T>              driver_{};
    std::function<void(const Sample&)> sink_;
};

// ─────────────────────────────────────────────────────────────────────────────
// makeSchedule<T> — convenience factory
// ─────────────────────────────────────────────────────────────────────────────
//
// Deduces the Sample type and returns a heap-allocated Schedule<T> as a
// unique_ptr<ISchedulable>. Right for storing in a homogeneous collection.
//
// For a single named schedule, prefer constructing Schedule<T> directly
// (keeps the concrete type visible and avoids the heap allocation).
//
//   auto sky = pbr::makeSchedule<pbr::SkySchedule>(
//       dayCycle, kSecondsPerDay,
//       [&engine](const pbr::Atmosphere& a) { engine.setAtmosphere(a); });
//   // sky is std::unique_ptr<ISchedulable>
//
template <typename T, typename Sink>
std::unique_ptr<ISchedulable> makeSchedule(T timeline, float cycleSeconds, Sink&& sink) {
    using Sample = decltype(std::declval<const T&>().sample(0.0f));
    return std::make_unique<Schedule<T>>(
        std::move(timeline),
        cycleSeconds,
        std::function<void(const Sample&)>(std::forward<Sink>(sink)));
}

}  // namespace mgfx::pbr
