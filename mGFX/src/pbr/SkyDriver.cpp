// mgfx/src/pbr/SkyDriver.cpp — SkyDriver implementation.
//
// This file is intentionally thin. The semantic weight is in the sub-primitives:
//   SkySchedule::sample  — keyframe interpolation + easing for the base arc
//   applySkyEvents       — folds the event queue (skyEventWeight × blendAtmosphere)
//
// SkyDriver adds exactly two behaviours on top:
//   1. Clock ownership: time_ advances by dt × timeScale_ each tick.
//   2. Expired-event pruning: events whose full window has elapsed are erased
//      from the vector so applySkyEvents never visits them again.
//
// recompute() is the single composition call — it calls both sub-primitives
// in the right order and caches the result in current_. Every mutating method
// ends with recompute() so current_ is always fresh after any state change.
//
#include "mgfx/pbr/SkyDriver.h"

#include <algorithm>   // std::remove_if
#include <utility>     // std::move

namespace mgfx::pbr {

SkyDriver::SkyDriver(SkySchedule base)
    : base_(std::move(base))
{
    recompute();
}

void SkyDriver::tick(float dt) noexcept {
    time_ += dt * timeScale_;

    // Erase events whose full window is behind us. An event is expired when
    // its local time (time_ - startTime) is >= its total duration. We skip
    // degenerate events (total <= 0) because their zero-duration window can
    // never "expire" in a meaningful sense — they are already zero-weight
    // no-ops and are harmless to keep. This mirrors the sentinel guard in
    // skyEventWeight (total <= 0.0f → weight 0 for all time).
    events_.erase(
        std::remove_if(events_.begin(), events_.end(),
            [this](const SkyEvent& e) noexcept {
                const float total = e.fadeIn + e.peakHold + e.fadeOut;
                return total > 0.0f && (time_ - e.startTime) >= total;
            }),
        events_.end());

    recompute();
}

void SkyDriver::setTime(float t) noexcept {
    time_ = t;
    recompute();
}

void SkyDriver::setBase(SkySchedule s) {
    base_ = std::move(s);
    recompute();
}

void SkyDriver::addEvent(SkyEvent e) {
    events_.push_back(std::move(e));
    // Recompute immediately so current() reflects the new event even when
    // tick() hasn't been called yet this frame.
    recompute();
}

void SkyDriver::clearEvents() noexcept {
    events_.clear();
    recompute();
}

void SkyDriver::recompute() noexcept {
    // P3 Authority→Snapshot: step 1 — sample the base day arc.
    // step 2 — layer all active transient events on top of it.
    // The combined result is the Atmosphere snapshot the engine will upload.
    Atmosphere acc = base_.sample(time_);
    current_ = applySkyEvents(acc, events_, time_);
}

}  // namespace mgfx::pbr
