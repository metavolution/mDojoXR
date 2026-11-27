#pragma once
//
// mgfx/pbr/TimeOfDay.h — deterministic time-of-day → Atmosphere driver
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — why a separate "time-of-day" layer
// ─────────────────────────────────────────────────────────────────────────────
//
// `Atmosphere` is the *static* mood snapshot consumed by the analytical
// sky and the IBL bake. Authoring it by hand is fine for a screenshot;
// for a running scene that lives 24 hours of game-time you want a
// continuous function `t → Atmosphere`. That function is the time-of-day
// driver.
//
// We pin four keyframes around the day:
//
//      t = 0.00  →  midnight   (deep night, stars/galaxy on, dim radiance)
//      t = 0.25  →  dawn       (warm horizon, cool zenith, ramping radiance)
//      t = 0.50  →  noon       (pale horizon, deep blue zenith, full radiance)
//      t = 0.75  →  dusk       (red-violet horizon, indigo zenith, declining)
//      t = 1.00  ≡  midnight   (wraps)
//
// `evaluateTimeOfDay(cfg, t)` linearly blends *every* `Atmosphere` field
// between adjacent keyframes, with a cosine ease on the local-segment
// parameter so transitions feel perceptually smooth instead of linearly
// abrupt. Output is deterministic: same `(cfg, t)` produces the same
// `Atmosphere` across runs and machines, which matters for two things:
//
//   1. The `IBLBakeScheduler` fingerprint is built from quantized
//      `Atmosphere` fields. Determinism here means a replay-able sky
//      animation produces a replay-able tile-bake schedule.
//   2. Tests can pin exact field values at exact times.
//
// ─────────────────────────────────────────────────────────────────────────────
// CONTRACT
// ─────────────────────────────────────────────────────────────────────────────
//
// Pure `pbr/` layer (P2). Depends on `Atmosphere.h`, nothing else. Does
// NOT touch Vulkan, the engine, the scene graph, the IBL bake. The
// expected wiring (when an engine eventually drives it):
//
//      // somewhere per-frame
//      const float t = wallClockSeconds() / dayLengthSeconds();
//      const auto  atmos = pbr::evaluateTimeOfDay(cfg, t);
//      engine.setAtmosphere(atmos);
//      // → IBLBakeScheduler::update(atmos) inside engine sees small Δ
//      //   between consecutive frames and takes the soft-drift path,
//      //   keeping the in-flight bake plan instead of restarting.
//
// Sentinel discipline (P1): `defaultTimeOfDay()` returns a config whose
// `noon` keyframe is `Atmosphere{}` — the same default the rest of the
// engine assumes when no time-of-day is wired up. So:
//
//      evaluateTimeOfDay(defaultTimeOfDay(), 0.5f) == Atmosphere{}
//
// is bit-exact (interpolation parameter is exactly 0 at the midpoint of
// the noon segment). Sliding the rest of the day around it never
// disturbs the noon-= -default invariant unless the caller authors
// non-default `noon` explicitly.
//
// ─────────────────────────────────────────────────────────────────────────────
// EDUCATIONAL NOTE — why cosine ease, not Catmull-Rom
// ─────────────────────────────────────────────────────────────────────────────
//
// Catmull-Rom across four control points would give C¹ continuity at the
// keyframes and slightly more "natural" overshoot on color components.
// We don't want overshoot here: a cosine ease is C¹ between segments and
// monotone within each segment, which means clamped tints stay clamped
// (no negative `groundTint` blips). Cheaper, too — one `cos` per call
// instead of four control-point weights. The sky doesn't care about
// curvature beyond C¹; the scheduler drift policy benefits from
// monotonicity.
//
#include "Atmosphere.h"

namespace mgfx::pbr {

// ─── Config: the 4 keyframes that define a day ────────────────────────────
//
// Authored as plain `Atmosphere` snapshots — no special editor format.
// A scene/preset can swap any keyframe to bend the day toward a mood
// (e.g., a "blood moon" preset overrides `midnight` with deep-red tints
// and `dusk` with magenta; noon stays default). The config is trivially
// copyable; pass by value or const-ref as convenient.
//
struct TimeOfDayConfig {
    Atmosphere midnight;   // t = 0.00
    Atmosphere dawn;       // t = 0.25
    Atmosphere noon;       // t = 0.50
    Atmosphere dusk;       // t = 0.75
};

// Returns the engine's opinionated default day:
//   * `noon` is `Atmosphere{}` (sentinel preserved — see header notes)
//   * `midnight` lights up stars, aurora, and the galactic band
//   * `dawn` / `dusk` warm/cool the horizon-zenith gradient and shade
//     `worldRadiance` toward the noon peak in a perceptually-smooth way.
TimeOfDayConfig defaultTimeOfDay() noexcept;

// Evaluate the day at fractional time `t`. Inputs outside [0, 1] wrap
// modulo 1 (so a wall-clock seconds counter divided by day-length can
// be passed straight in without normalizing). Pure: no globals, no I/O,
// fully `noexcept`, deterministic across runs and machines.
Atmosphere evaluateTimeOfDay(const TimeOfDayConfig& cfg, float t) noexcept;

}  // namespace mgfx::pbr
