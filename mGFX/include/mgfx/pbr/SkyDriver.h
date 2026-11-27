#pragma once
//
// mgfx/pbr/SkyDriver.h — stateful sky authority (P3: Authority → Snapshot → GPU)
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL
// ─────────────────────────────────────────────────────────────────────────────
//
// `SkySchedule` and `SkyEvent` are *pure, stateless* data structures: given a
// parametric time `t` they produce an `Atmosphere` snapshot but own no clock
// and advance no state. `SkyDriver` is the missing stateful authority at the
// top of that stack — the single composition site (P9) that:
//
//   1. Owns the clock (time_, timeScale_)
//   2. Owns the base day arc (SkySchedule base_)
//   3. Owns the transient event queue (vector<SkyEvent> events_)
//   4. Produces a cached Atmosphere snapshot (current_) after every mutation
//
// The canonical per-frame loop:
//
//   driver.tick(dt);                            // advance time, prune events
//   engine.setAtmosphere(driver.current());     // P3: Snapshot → GPU
//
// That two-liner is the entire integration surface. Everything below it —
// keyframe interpolation, easing, event envelopes, celestial compositing —
// is delegated to SkySchedule::sample and applySkyEvents.
//
// ─────────────────────────────────────────────────────────────────────────────
// MUTUAL EXCLUSIVITY — SkyDriver vs Engine::setSkySchedule / advanceSkyTime
// ─────────────────────────────────────────────────────────────────────────────
//
// `Engine` exposes a simpler built-in sky driver via `setSkySchedule` +
// `advanceSkyTime`. Both paths ultimately call `engine.setAtmosphere(...)`.
// Using both simultaneously is undefined: whichever call arrives last each
// frame wins, producing inconsistent frame-to-frame atmosphere state.
//
// Rules:
//   * Using SkyDriver: call `engine.setAtmosphere(driver.current())` yourself
//     each frame. Do NOT also call `setSkySchedule` / `advanceSkyTime`.
//   * Using Engine::setSkySchedule: let the engine advance the sky internally.
//     Do NOT also create or tick a SkyDriver into `setAtmosphere`.
//
// The two are alternative strategies, not layers. Pick one per scene.
//
// ─────────────────────────────────────────────────────────────────────────────
// COMPOSITION PATTERN — base schedule + transient events
// ─────────────────────────────────────────────────────────────────────────────
//
//   SkyDriver::recompute() order:
//     acc  = base_.sample(time_)              ← long-arc day cycle
//     acc  = applySkyEvents(acc, events_, t)  ← layered transient bursts
//     current_ = acc
//
// The base schedule is the steady-state signal (earthDayCycle, bloodMoonNight,
// auroraNight, or any custom authored schedule). Events are perturbations on
// top — lightning, eclipse, sandstorm, meteor shower. Because applySkyEvents
// folds events in vector order, later-inserted events layer over earlier ones
// for overlapping windows; non-overlapping events are order-insensitive.
//
// To compose two macro sky states (e.g., earthDayCycle + overcastModifier),
// use blendSchedules() to produce a single merged SkySchedule, then pass that
// as the base. SkyDriver is not the right site for schedule-level composition.
//
// ─────────────────────────────────────────────────────────────────────────────
// CONTRACT
// ─────────────────────────────────────────────────────────────────────────────
//
// Pure pbr/ layer (P2). Depends on SkyEvent.h only (which transitively pulls
// in SkySchedule.h and Atmosphere.h). No Vulkan, no engine, no scene graph.
//
// Sentinel discipline (P1):
//   * Default-constructed SkyDriver → current() == Atmosphere{}
//   * Empty base + no events at any time → current() == Atmosphere{}
//   * clearEvents() + setBase({}) → current() == Atmosphere{}
//
// Allocation note: tick/setTime/clearEvents/recompute are noexcept (no heap
// allocation — erase-remove shrinks the existing vector in place; recompute
// writes to current_, a pre-existing field). addEvent and setBase may allocate
// (push_back / SkySchedule copy) and are therefore not noexcept.
//
#include <cstddef>
#include <vector>

#include "SkyEvent.h"   // transitively includes: SkySchedule.h, Atmosphere.h

namespace mgfx::pbr {

class SkyDriver {
public:
    // Default-constructed driver: time=0, empty base, no events.
    // current() returns Atmosphere{} — the sentinel zero-contribution sky.
    SkyDriver() = default;

    // Construct with an initial base schedule and immediately recompute.
    // Equivalent to default-construct + setBase(base).
    explicit SkyDriver(SkySchedule base);

    // ─── Time control ──────────────────────────────────────────────────────
    //
    // tick(dt) is the primary per-frame call. It advances time by dt *
    // timeScale, prunes fully-expired events (those whose entire window —
    // fadeIn + peakHold + fadeOut — has passed), and caches a fresh snapshot.
    // Pass dt in the same unit the base SkySchedule was authored in: for a
    // normalized [0,1] day fraction, dt = (secondsElapsed / secondsPerDay).
    void  tick(float dt) noexcept;

    // Seek to an absolute time. Useful for cutscene scrubbing, initial
    // placement at a specific time of day, or replaying a recorded sequence.
    // Does not prune events — expired events are evaluated at weight 0 and
    // will be pruned on the next tick() call.
    void  setTime(float t) noexcept;
    float time()           const noexcept { return time_; }

    // Time scale multiplier applied to dt inside tick():
    //   1.0  → real speed (default)
    //   0.0  → pause (time_ does not advance, current_ stays frozen)
    //   2.0  → double speed (useful for time-lapse shots)
    //  -1.0  → reverse (runs the schedule backwards)
    //
    // NOTE — event pruning is unidirectional (forward time only). With
    // timeScale_ < 0 the prune condition `(time_ - startTime) >= total` never
    // fires for events that haven't started yet from the reverse perspective.
    // Those events carry zero weight and are harmless, but they accumulate.
    // Call clearEvents() before reversing direction to avoid this build-up.
    void  setTimeScale(float s) noexcept { timeScale_ = s; }
    float timeScale()           const noexcept { return timeScale_; }

    // ─── Base schedule ─────────────────────────────────────────────────────
    //
    // The base schedule is the long-arc steady-state signal. Swapping it
    // (e.g., earthDayCycle → bloodMoonNight for a narrative beat) retains
    // the current time and live event queue, so in-flight events continue
    // compositing on top of the new base without interruption.
    void               setBase(SkySchedule s);
    const SkySchedule& base() const noexcept { return base_; }

    // ─── Transient event queue ─────────────────────────────────────────────
    //
    // Events are layered on top of the base schedule at every recompute.
    // addEvent() triggers an immediate recompute so current() reflects the
    // new event even if tick() hasn't been called yet this frame.
    //
    // Expired events (past their fadeOut window at the current time_) are
    // pruned automatically in tick(). To flush all events early (e.g., on
    // scene transition), call clearEvents().
    void                         addEvent(SkyEvent e);
    void                         clearEvents() noexcept;
    const std::vector<SkyEvent>& events()      const noexcept { return events_; }
    std::size_t                  eventCount()  const noexcept { return events_.size(); }

    // ─── Output ────────────────────────────────────────────────────────────
    //
    // Composited atmosphere snapshot — always valid, always fresh after any
    // mutating call. The reference is stable between mutations; it is not
    // invalidated by const accessors (time(), base(), events(), etc.).
    //
    // Engine integration (the P3 Snapshot→GPU step):
    //   engine.setAtmosphere(driver.current());
    const Atmosphere& current() const noexcept { return current_; }

private:
    // Recompute current_ from base_ and events_ at time_.
    // Called at the tail of every mutating operation (tick, setTime,
    // setBase, addEvent, clearEvents) to keep current_ always fresh.
    void recompute() noexcept;

    SkySchedule           base_{};
    std::vector<SkyEvent> events_{};
    float                 time_      = 0.0f;
    float                 timeScale_ = 1.0f;
    Atmosphere            current_{};      // cached composite; updated on every mutation
};

}  // namespace mgfx::pbr
