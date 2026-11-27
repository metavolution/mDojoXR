#pragma once
//
// mgfx/pbr/KeyframeSampler.h — the one timeline-sampling algorithm, generalized
//
// ─────────────────────────────────────────────────────────────────────────────
// WHY THIS EXISTS
// ─────────────────────────────────────────────────────────────────────────────
//
// Every N-keyframe schedule in mgfx/pbr/ (SkySchedule, CameraSchedule,
// MaterialTimeline, LightRigTimeline, ColorGradeSchedule) answers the same
// question:
//
//     "Given keyframes sorted by time and a query time t, which two keyframes
//      bracket t, how far between them are we (after easing), and what is the
//      blended snapshot?"
//
// The algorithm — empty/single sentinels, the Clamp-vs-Cyclic out-of-span
// policy, the upper_bound bracket search, and the wrap-segment handling — is
// identical across schedule types. Only three things differ per type: how a
// keyframe exposes (time, easing, value), how two values blend, and the
// sentinel value for an empty schedule. This header captures the shared logic
// once so a new schedule type is ~10 lines of accessors, not ~60 lines of
// fiddly branch logic that drifts independently.
//
// ─────────────────────────────────────────────────────────────────────────────
// CONTRACT (caller supplies)
// ─────────────────────────────────────────────────────────────────────────────
//
//   kfs        sorted-ascending-by-time keyframes (the add() invariant)
//   timeOf     (const KF&) -> float          keyframe's parametric time
//   easeOf     (const KF&) -> SkyEasing        shape of the segment ENDING here
//   valueOf    (const KF&) -> Snapshot         the snapshot this keyframe holds
//   blend      (const Snapshot&, const Snapshot&, float u) -> Snapshot
//   sentinel   Snapshot                        returned for an empty schedule
//
// Behaviour:
//   * empty                → sentinel
//   * single keyframe      → that value verbatim
//   * Clamp out-of-span    → first / last value verbatim
//   * Cyclic out-of-span   → wrap into [first, first+cycleSpan) then blend
//   * generic interior     → blend(prev, next, easeCurve(u, easeOf(next)))
//   * co-located keyframes → the later keyframe wins (degenerate-duration guard)
//
// Pure pbr/ layer (P2), header-only. Depends on SkySchedule.h (SkyEasing +
// easeCurve) and STL only. Lives in `detail` — a tool for schedule types, not
// a public surface.
//
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "SkySchedule.h"   // SkyEasing + easeCurve — the shared easing vocabulary

namespace mgfx::pbr::detail {

// How a schedule behaves for query times outside the authored keyframe span.
enum class LoopPolicy : std::uint8_t {
    Cyclic = 0,   // wrap modulo cycleSpan; last → first across the wrap segment
    Clamp  = 1,   // saturate to the first / last value
};

// Wrap a parametric `t` into [0, span). The single home for what used to be a
// per-schedule anonymous `wrap()` helper. `span` is assumed > 0 (schedules
// enforce this in setCycleSpan()).
inline float wrapParametric(float t, float span) noexcept {
    const float r = std::fmod(t, span);
    return r < 0.0f ? r + span : r;
}

// Generic keyframe sampler — see the header banner for the full contract.
template <class KF, class TimeOf, class EaseOf, class ValueOf, class Blend, class Snapshot>
Snapshot sampleKeyframes(const std::vector<KF>& kfs, float t,
                         LoopPolicy policy, float cycleSpan,
                         TimeOf timeOf, EaseOf easeOf, ValueOf valueOf,
                         Blend blend, Snapshot sentinel) noexcept {
    if (kfs.empty())     return sentinel;                 // P1 sentinel default
    if (kfs.size() == 1) return valueOf(kfs.front());     // verbatim — no blend

    const KF&   first  = kfs.front();
    const KF&   last   = kfs.back();
    const float firstT = timeOf(first);
    const float lastT  = timeOf(last);

    // ─── Out-of-span handling ────────────────────────────────────────────────
    if (policy == LoopPolicy::Clamp) {
        if (t <= firstT) return valueOf(first);
        if (t >= lastT)  return valueOf(last);
    } else {
        t = firstT + wrapParametric(t - firstT, cycleSpan);
    }

    // ─── Bracket search: first keyframe whose time is strictly greater than t ─
    auto upper = std::upper_bound(kfs.begin(), kfs.end(), t,
        [&](float key, const KF& kf) { return key < timeOf(kf); });

    // The Cyclic wrap segment (last → first) is reachable from either end.
    auto wrapSegment = [&](float u) {
        return blend(valueOf(last), valueOf(first), easeCurve(u, easeOf(first)));
    };

    if (upper == kfs.begin()) {
        if (policy == LoopPolicy::Cyclic) {
            const float dur = (firstT + cycleSpan) - lastT;
            const float u   = dur > 1e-9f ? (t + cycleSpan - lastT) / dur : 0.0f;
            return wrapSegment(u);
        }
        return valueOf(first);
    }
    if (upper == kfs.end()) {
        const float dur = (firstT + cycleSpan) - lastT;
        const float u   = dur > 1e-9f ? (t - lastT) / dur : 0.0f;
        return wrapSegment(u);
    }

    // ─── Generic interior segment ────────────────────────────────────────────
    const KF&   next = *upper;
    const KF&   prev = *(upper - 1);
    const float dur  = timeOf(next) - timeOf(prev);
    if (dur <= 1e-9f) return valueOf(next);               // co-located tiebreaker
    const float u = (t - timeOf(prev)) / dur;
    return blend(valueOf(prev), valueOf(next), easeCurve(u, easeOf(next)));
}

}  // namespace mgfx::pbr::detail
