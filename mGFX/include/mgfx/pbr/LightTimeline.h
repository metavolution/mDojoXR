#pragma once
//
// mgfx/pbr/LightTimeline.h — N-keyframe light animation schedule
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — LightTimeline vs LightMorph
// ─────────────────────────────────────────────────────────────────────────────
//
// `LightMorph` is the two-endpoint primitive: A → B over a single duration.
// It handles transitions with exactly two light states — spotlight fade-in,
// candle flicker pulse, moon-to-sun morph.
//
// `LightTimeline` is the N-keyframe schedule for effects that need more than
// two stops:
//
//   deep-night → pre-dawn dim → dawn warm → day cool → golden hour → dusk
//   storm-off → overcast fill → lightning key → post-flash roll-off
//   idle low fill → alert bright → alarm strobe → cool-down return
//
// It is the direct light analogue of `MaterialTimeline` (MaterialTimeline.h):
//
//   MaterialTimeline sequences N Material    snapshots at parametric times
//   LightTimeline    sequences N LightDescriptor snapshots at parametric times
//
// Both are pure value types: a sorted vector of keyframes, a loop policy,
// and a cycle span. Both expose `sample(t) → snapshot` and a `blendX()`
// composition primitive for layering a modifier timeline over a base.
//
// ─────────────────────────────────────────────────────────────────────────────
// RELATIONSHIP TO blendLight()
// ─────────────────────────────────────────────────────────────────────────────
//
// `sample()` calls `blendLight(prev.light, next.light, eased_u)` internally.
// All invariants of `blendLight()` propagate automatically:
//
//   * Kind-mismatch guard: if two adjacent keyframes have different kinds,
//     the segment between them always returns the earlier keyframe's light —
//     the shader's kind-dispatch stays deterministic throughout.
//
//   * NLERP guard: antipodal Directional directions in adjacent keyframes
//     fall back to the earlier keyframe's direction rather than producing NaN.
//
//   * Endpoint identity: sample(kf.time) == kf.light bit-identically for
//     both the prev and next endpoints of every segment.
//
// ─────────────────────────────────────────────────────────────────────────────
// PARAMETRIC T — caller-defined unit
// ─────────────────────────────────────────────────────────────────────────────
//
// `t` is a dimensionless scalar; its unit (seconds, normalised fraction,
// narrative cue index) is the caller's choice:
//
//   cycleSpan = 86400.0f, keyframes at {0, 21600, 43200, 64800}
//   → 24-hour day cycle with beats every 6 hours (00:00, 06:00, 12:00, 18:00)
//
//   cycleSpan = 1.0f, keyframes at {0.0, 0.25, 0.5, 0.75}
//   → classic 4-stop quarter-normalised arc (matches SkySchedule convention)
//
// ─────────────────────────────────────────────────────────────────────────────
// EASING — per-keyframe incoming segment shape
// ─────────────────────────────────────────────────────────────────────────────
//
// `easeIn` on a keyframe shapes the *incoming* segment — the transition
// that ends at that keyframe. The first keyframe's `easeIn` is unused in
// Clamp mode; in Cyclic mode it shapes the wrap-segment (last → first).
//
// Authoring easing per-keyframe (not per-segment with a parallel vector)
// means inserting a new keyframe between two existing ones is a single
// `add()` call — no paired-vector dance, no index bookkeeping.
//
// EaseCurve vocabulary (from MaterialMorph.h):
//   Linear     — constant angular velocity; good for scripted-cue sync
//   SmoothStep — Hermite C¹, default; light transitions feel natural
//   EaseIn     — accelerates into the next keyframe (anticipation)
//   EaseOut    — decelerates into arrival (settle/land)
//   EaseInOut  — Perlin C², sub-frame jerk-free, best for cinematic arcs
//   Pulse      — peaks at midpoint, returns to prev; for "flash" highlights
//
// ─────────────────────────────────────────────────────────────────────────────
// LOOP MODES (reused from MaterialTimeline.h / TimelineLoopMode)
// ─────────────────────────────────────────────────────────────────────────────
//
//   Clamp  — t before first.time → first.light; t after last.time → last.light.
//             Right for one-shot sequences: cue-driven lighting change, explosion
//             fade, power-up illuminate sequence.
//
//   Cyclic — t wraps modulo `cycleSpan`. The gap between last.time and
//             (first.time + cycleSpan) is a live blend segment: last.light
//             smoothly returns to first.light across the wrap. Right for
//             ambient loops: circadian rhythm, lighthouse strobe, neon flicker.
//
// ─────────────────────────────────────────────────────────────────────────────
// CONTRACT
// ─────────────────────────────────────────────────────────────────────────────
//
//   1. Empty schedule    → sample(t) == LightDescriptor{} for all t.
//   2. Single keyframe   → sample(t) == that keyframe's light for all t.
//   3. Exact time match  → sample(kf.time) == kf.light, bit-identical.
//   4. Kind-mismatch     → adjacent keyframes of different kinds produce
//                          the earlier keyframe's light for the full segment.
//   5. Clamp outside     → sample(t ≤ first.time) == first.light verbatim.
//                          sample(t ≥ last.time)  == last.light  verbatim.
//   6. Cyclic wrap       → sample at wrap midpoint blends last and first lights.
//   7. Determinism       → pure float math, no globals, no RNG.
//
// ─────────────────────────────────────────────────────────────────────────────
//
// References:
//   mgfx/pbr/MaterialTimeline.h  — material analogue; same architectural pattern
//   mgfx/pbr/LightMorph.h        — two-endpoint driver; blendLight() primitive
//   mgfx/pbr/SkySchedule.h       — atmosphere analogue; shared TimelineLoopMode
//   mgfx/pbr/Light.h             — LightDescriptor, LightKind
//
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "LightMorph.h"        // blendLight, LightDescriptor, EaseCurve, detail::
#include "MaterialTimeline.h"  // TimelineLoopMode (shared scheduling vocabulary)

namespace mgfx::pbr {

// ─── LightKeyframe ────────────────────────────────────────────────────────
//
// One stop in a light animation timeline. `time` is in the caller's
// parametric units (seconds, normalised fraction, or any monotone scalar).
//
// `easeIn` shapes the segment that *ends* at this keyframe. For the first
// keyframe, easeIn is ignored (Clamp mode) or applied to the Cyclic
// wrap-segment (last → this) instead.
//
// `name` is purely for debug / preset bookkeeping — sample() never reads it.
struct LightKeyframe {
    float           time   = 0.0f;
    LightDescriptor light{};
    EaseCurve       easeIn = EaseCurve::SmoothStep;
    std::string     name{};
};

// ─── LightTimeline ────────────────────────────────────────────────────────
//
// Pure value type — copy/move freely, store in std::vector, embed in scene
// node payloads. No virtual methods, no opaque heap state. One per
// animated light; tick externally and pass sample() result to the engine.
//
//   LightTimeline dayArc;
//   dayArc.add(0.0f,  moonDesc,   EaseCurve::SmoothStep, "deep-night");
//   dayArc.add(0.25f, dawnDesc,   EaseCurve::EaseOut,    "dawn");
//   dayArc.add(0.5f,  noonDesc,   EaseCurve::SmoothStep, "noon");
//   dayArc.add(0.75f, duskDesc,   EaseCurve::EaseIn,     "dusk");
//   dayArc.setCycleSpan(1.0f);
//   dayArc.setLoopMode(TimelineLoopMode::Cyclic);
//
//   // Per-frame:
//   dayT = std::fmod(worldTime / kDayLength, 1.0f);
//   auto reg = engine.currentLights();
//   reg.slots[sunSlot] = dayArc.sample(dayT);
//   engine.setLights(reg);
//
class LightTimeline {
public:
    LightTimeline() = default;

    // ── Keyframe authoring ────────────────────────────────────────────

    // Append a keyframe at `time`. Inserts in sorted position so calls
    // may arrive in any order. Duplicate times are inserted after existing
    // keyframes at the same time (stable ordering; the last-added wins at
    // exact-match queries via the right-side upper_bound anchor).
    void add(float time, const LightDescriptor& ld,
             EaseCurve easeIn = EaseCurve::SmoothStep,
             std::string name = {}) {
        detail::requireFiniteTimelineTime(time);
        LightKeyframe kf;
        kf.time   = time;
        kf.light  = ld;
        kf.easeIn = easeIn;
        kf.name   = std::move(name);
        const auto pos = std::upper_bound(
            keyframes_.begin(), keyframes_.end(), time,
            [](float t, const LightKeyframe& k) { return t < k.time; });
        keyframes_.insert(pos, std::move(kf));
    }

    // Validate before replacing; retain input order among duplicate times.
    void setKeyframes(std::vector<LightKeyframe> ks) {
        for (const auto& key : ks) detail::requireFiniteTimelineTime(key.time);
        std::stable_sort(ks.begin(), ks.end(),
            [](const LightKeyframe& a, const LightKeyframe& b) {
                return a.time < b.time;
            });
        keyframes_ = std::move(ks);
    }

    void clear() noexcept { keyframes_.clear(); }

    // ── Loop policy ───────────────────────────────────────────────────

    void             setLoopMode(TimelineLoopMode m) noexcept { loopMode_ = m; }
    TimelineLoopMode loopMode()                const noexcept { return loopMode_; }

    // Total period for Cyclic mode. Non-finite or non-positive values use 1.0.
    // Default 1.0 matches "t is a normalised [0,1] fraction".
    void  setCycleSpan(float s) noexcept { cycleSpan_ = std::isfinite(s) && s > 0.0f ? s : 1.0f; }
    float cycleSpan()     const noexcept { return cycleSpan_; }

    // ── Accessors ─────────────────────────────────────────────────────

    std::size_t size()  const noexcept { return keyframes_.size(); }
    bool        empty() const noexcept { return keyframes_.empty(); }
    const std::vector<LightKeyframe>& keyframes() const noexcept { return keyframes_; }

    // ── sample() ──────────────────────────────────────────────────────
    //
    // Evaluate at `t`; copying descriptor labels may allocate and throw.
    //
    // ALGORITHM (segment lookup + eased lerp):
    //   1. Adjust `t` for loop mode (wrap or clamp to authored span).
    //   2. Binary-search for the first keyframe strictly after tSample (O(log N)).
    //   3. The live segment runs from `prev` to `next`. Compute local
    //      u = (tSample − prev.time) / segLen.
    //   4. Shape u via next.easeIn → eased_u ∈ [0,1].
    //   5. Return blendLight(prev.light, next.light, eased_u).
    //
    // CYCLIC WRAP-SEGMENT:
    //   If `tSample > last.time` (after wrapping), we are in the gap between
    //   the last keyframe and the cycle endpoint (first.time + cycleSpan).
    //   Blend last.light → first.light using first.easeIn — semantically
    //   correct because the first keyframe is the *arrival* of this segment.
    //
    LightDescriptor sample(float t) const {
        if (keyframes_.empty())      return LightDescriptor{};
        if (keyframes_.size() == 1)  return keyframes_[0].light;

        const float tFirst = keyframes_.front().time;
        const float tLast  = keyframes_.back().time;
        if (!std::isfinite(t) || !std::isfinite(tFirst) || !std::isfinite(tLast))
            return keyframes_.front().light;

        float ts = t;

        if (loopMode_ == TimelineLoopMode::Cyclic) {
            if (!detail::wrapTimelineTime(t, tFirst, cycleSpan_, ts))
                return keyframes_.front().light;
        } else {
            if (ts < tFirst) return keyframes_.front().light;
            if (ts >= tLast)  return keyframes_.back().light;
        }

        const auto it = std::upper_bound(
            keyframes_.begin(), keyframes_.end(), ts,
            [](float q, const LightKeyframe& k) { return q < k.time; });

        if (it == keyframes_.begin()) return keyframes_.front().light;

        if (it == keyframes_.end()) {
            // Cyclic wrap-segment: ts ∈ (tLast, tFirst + cycleSpan_).
            const LightKeyframe& prev = keyframes_.back();
            const LightKeyframe& next = keyframes_.front();
            const float wrapEnd = tFirst + cycleSpan_;
            const float segLen  = wrapEnd - prev.time;
            const float u       = segLen > 0.0f ? (ts - prev.time) / segLen : 1.0f;
            return blendLight(prev.light, next.light,
                              detail::applyEase(next.easeIn, clamp01(u)));
        }

        const LightKeyframe& next = *it;
        const LightKeyframe& prev = *(it - 1);

        if (ts <= prev.time) return prev.light;
        if (ts >= next.time) return next.light;

        const float segLen = next.time - prev.time;
        const float u      = segLen > 0.0f ? (ts - prev.time) / segLen : 1.0f;
        return blendLight(prev.light, next.light,
                          detail::applyEase(next.easeIn, clamp01(u)));
    }

private:
    std::vector<LightKeyframe> keyframes_{};
    TimelineLoopMode           loopMode_  = TimelineLoopMode::Clamp;
    float                      cycleSpan_ = 1.0f;

    static constexpr float clamp01(float v) noexcept {
        return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    }
};

// ─── blendTimelines (LightTimeline overload) ──────────────────────────────
//
// Evaluate both timelines at `t` and blend the resulting LightDescriptors
// by `weight ∈ [0,1]`. Descriptor copies may allocate and throw.
//
// PATTERN — mood/event overlay without keyframe explosion:
//
//   const float storm = stormIntensity.value();   // driven by weather sim
//   reg.slots[fill] = blendTimelines(clearDayArc, stormArc, t, storm);
//
// This is the light analogue of `blendTimelines()` from MaterialTimeline.h
// and `blendSchedules()` from SkySchedule.h — the same composable-mood
// pattern applied to lights instead of surfaces or skies.
//
//   weight = 0  → base.sample(t)     exactly
//   weight = 1  → modifier.sample(t) exactly
//
inline LightDescriptor blendTimelines(const LightTimeline& base,
                                       const LightTimeline& modifier,
                                       float                t,
                                       float                weight) {
    const float w = weight < 0.0f ? 0.0f : (weight > 1.0f ? 1.0f : weight);
    if (w <= 0.0f) return base.sample(t);
    if (w >= 1.0f) return modifier.sample(t);
    return blendLight(base.sample(t), modifier.sample(t), w);
}

}  // namespace mgfx::pbr
