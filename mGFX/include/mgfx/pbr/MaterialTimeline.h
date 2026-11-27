#pragma once
//
// mgfx/pbr/MaterialTimeline.h — N-keyframe material animation schedule
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — MaterialTimeline vs MaterialMorph
// ─────────────────────────────────────────────────────────────────────────────
//
// `MaterialMorph` is the two-endpoint primitive: A → B over a single
// duration. It handles effects with exactly two surface states — rain
// accumulation, ember pulse, charge-up glow.
//
// `MaterialTimeline` is the N-keyframe schedule for effects that need
// more than two stops:
//
//   chrome → heat-tinted → glowing ember → sooted black   (forge cycle)
//   dry paint → damp → soaked → cracked-dry               (weathering arc)
//   neutral metal → charged iridescence → discharge snap  (power-up beat)
//   alien skin idle → alarmed → enraged → calming          (behavioural rig)
//
// It is the direct material analogue of `SkySchedule` (SkySchedule.h):
//
//   SkySchedule      sequences N Atmosphere snapshots at parametric times
//   MaterialTimeline sequences N Material  snapshots at parametric times
//
// Both are pure value types: a sorted vector of keyframes, a loop policy,
// and a cycle span. Both expose `sample(t) → snapshot` and a `blendX()`
// composition primitive for layering a modifier over a base timeline.
//
// ─────────────────────────────────────────────────────────────────────────────
// RELATIONSHIP TO mix()
// ─────────────────────────────────────────────────────────────────────────────
//
// `sample()` calls `pbr::mix(prev.mat, next.mat, eased_u, mask)` internally.
// All sentinel and mask invariants of `mix()` propagate automatically:
//
//   * A timeline whose every keyframe leaves iridescence at its sentinel
//     value (kIridescenceFactorIdentity = 0) will produce a zero-iridescence
//     material for every t — the shader's `iridFactor > 0` bypass stays hot.
//
//   * A masked `sample(t, MixMask::Surface)` only evolves the physical surface
//     (albedo, roughness, metallic) while textures and specular lobes stay
//     at the first keyframe's values verbatim. Useful for compositing a
//     surface-only damage arc over a scene-authored material.
//
// ─────────────────────────────────────────────────────────────────────────────
// PARAMETRIC T — caller-defined unit
// ─────────────────────────────────────────────────────────────────────────────
//
// `t` is a dimensionless scalar; its unit (seconds, normalised fraction,
// narrative cue index) is the caller's choice. Add keyframes at times that
// make authoring intent obvious:
//
//   cycleSpan = 10.0f, keyframes at {0.0, 3.0, 7.0}
//   → "10-second cycle with beats at 3 s and 7 s"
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
//   Linear     — constant velocity, good for scripted-cue synchronisation
//   SmoothStep — Hermite C¹, default; material transitions feel smooth
//   EaseIn     — accelerates into the next keyframe (anticipation)
//   EaseOut    — decelerates into arrival (settle/land)
//   EaseInOut  — Perlin C², sub-frame jerk-free, best for camera-linked arcs
//   Pulse      — peaks at midpoint, returns to prev; for "flash" highlights
//
// ─────────────────────────────────────────────────────────────────────────────
// LOOP MODES
// ─────────────────────────────────────────────────────────────────────────────
//
//   Clamp  — t before first.time → first.mat; t after last.time → last.mat.
//             Right for one-shot arcs: forging sequence, damage state, charge.
//
//   Cyclic — t wraps modulo `cycleSpan` so the sequence repeats indefinitely.
//             The gap between last.time and (first.time + cycleSpan) is a live
//             blend segment: last.mat smoothly returns to first.mat across the
//             wrap. Right for ambient loops: breathing material, day-night
//             surface response, weather pulse, animated emissive rigs.
//
// ─────────────────────────────────────────────────────────────────────────────
// CONTRACT (invariants test-pinnable without compilation)
// ─────────────────────────────────────────────────────────────────────────────
//
//   1. Empty schedule    → sample(t) == Material{} for all t.
//   2. Single keyframe   → sample(t) == that keyframe's material for all t.
//   3. Exact time match  → sample(kf.time) == kf.mat, bit-identical.
//   4. Sentinel          → if every keyframe has feature F at its sentinel,
//                          sample(t) also has F at sentinel for all t.
//                          (forwarded from mix()'s sentinel preservation)
//   5. Clamp outside     → sample(t ≤ first.time) == first.mat verbatim.
//                          sample(t ≥ last.time)  == last.mat  verbatim.
//   6. Cyclic wrap       → sample at wrap midpoint blends last and first mats.
//   7. Determinism       → pure float math, no globals, no RNG, noexcept.
//
// ─────────────────────────────────────────────────────────────────────────────
//
// References:
//   mgfx/pbr/SkySchedule.h     — atmosphere analogue; same architectural pattern
//   mgfx/pbr/MaterialMorph.h   — two-endpoint driver; EaseCurve / MorphMode
//   mgfx/pbr/MaterialMix.h     — mix() primitive; MixMask sub-system selection
//   KHR_materials_* specifications — surface model this schedule authors over
//   Penner 2003, "Programming Game AI by Example" §3 — easing catalogue
//
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "MaterialMorph.h"  // EaseCurve, detail::applyEase, MixMask, mix()

namespace mgfx::pbr {

// ─── TimelineLoopMode ─────────────────────────────────────────────────────
enum class TimelineLoopMode : std::uint8_t {
    Clamp  = 0,  // saturate at first/last keyframe outside authored span
    Cyclic = 1,  // wrap t modulo cycleSpan; last keyframe blends back to first
};

namespace detail {
inline void requireFiniteTimelineTime(float time) {
    if (!std::isfinite(time))
        throw std::invalid_argument("timeline keyframe time must be finite");
}

// Use double for the subtraction and modulo: finite float endpoints can
// overflow when subtracted in float, and an integer cast is not safe for
// arbitrarily large cycle counts. Invalid inputs fall back to the first key.
[[nodiscard]] inline bool wrapTimelineTime(float time, float first, float span,
                                           float& result) noexcept {
    if (!std::isfinite(time) || !std::isfinite(first) ||
        !std::isfinite(span) || span <= 0.0f) return false;
    const double start = static_cast<double>(first);
    const double period = static_cast<double>(span);
    constexpr double limit = static_cast<double>(std::numeric_limits<float>::max());
    if (start + period > limit) return false;
    double remainder = std::fmod(static_cast<double>(time) - start, period);
    if (remainder < 0.0) remainder += period;
    const double wrapped = start + remainder;
    if (!std::isfinite(wrapped) || wrapped < -limit || wrapped > limit) return false;
    result = static_cast<float>(wrapped);
    // Rounding may place the float at the exclusive end of the cycle.
    if (static_cast<double>(result) >= start + period) result = first;
    return true;
}
} // namespace detail

// ─── MaterialKeyframe ─────────────────────────────────────────────────────
//
// One stop in a material animation timeline. `time` is in the caller's
// parametric units (seconds, normalised fraction, or any monotone scalar).
//
// `easeIn` shapes the segment that *ends* at this keyframe. For the first
// keyframe, easeIn is ignored (Clamp mode) or applied to the Cyclic
// wrap-segment (last → this) instead.
//
// `name` is purely for debug / preset bookkeeping — sample() never reads it.
struct MaterialKeyframe {
    float       time   = 0.0f;
    Material    mat{};
    EaseCurve   easeIn = EaseCurve::SmoothStep;
    std::string name{};
};

// ─── MaterialTimeline ─────────────────────────────────────────────────────
//
// Pure value type — copy/move freely, store in std::vector, embed in scene
// node payloads. No virtual methods, no opaque heap state. One per
// animated surface; tick externally and pass sample() result to the engine.
//
//   MaterialTimeline forge;
//   forge.add(0.0f,  preset::chrome(),           EaseCurve::SmoothStep, "cool");
//   forge.add(3.0f,  preset::heatedMetal(),      EaseCurve::EaseIn,     "heat");
//   forge.add(7.0f,  preset::emissivePanel(),    EaseCurve::SmoothStep, "peak");
//   forge.add(10.0f, preset::rustedIron(),       EaseCurve::EaseOut,    "cool");
//   forge.setCycleSpan(10.0f);
//   forge.setLoopMode(TimelineLoopMode::Cyclic);
//
//   // Per-frame:
//   forgeT += dt;
//   engine.setMaterial(forgeId, forge.sample(forgeT));
//
class MaterialTimeline {
public:
    MaterialTimeline() = default;

    // ── Keyframe authoring ────────────────────────────────────────────

    // Append a keyframe at `time`. Inserts in sorted position so calls
    // may arrive in any order. Duplicate times are inserted after existing
    // keyframes at the same time (stable ordering; the last-added wins at
    // exact-match queries via the right-side upper_bound anchor).
    void add(float time, const Material& m,
             EaseCurve easeIn = EaseCurve::SmoothStep,
             std::string name = {}) {
        detail::requireFiniteTimelineTime(time);
        MaterialKeyframe kf;
        kf.time   = time;
        kf.mat    = m;
        kf.easeIn = easeIn;
        kf.name   = std::move(name);
        const auto pos = std::upper_bound(
            keyframes_.begin(), keyframes_.end(), time,
            [](float t, const MaterialKeyframe& k) { return t < k.time; });
        keyframes_.insert(pos, std::move(kf));
    }

    // Validate before replacing; retain input order among duplicate times.
    void setKeyframes(std::vector<MaterialKeyframe> ks) {
        for (const auto& key : ks) detail::requireFiniteTimelineTime(key.time);
        std::stable_sort(ks.begin(), ks.end(),
            [](const MaterialKeyframe& a, const MaterialKeyframe& b) {
                return a.time < b.time;
            });
        keyframes_ = std::move(ks);
    }

    void clear() noexcept { keyframes_.clear(); }

    // ── Loop policy ───────────────────────────────────────────────────

    void             setLoopMode(TimelineLoopMode m)  noexcept { loopMode_  = m; }
    TimelineLoopMode loopMode()                  const noexcept { return loopMode_; }

    // Total period for Cyclic mode. Non-finite or non-positive values use 1.0.
    // Default 1.0 matches "t is a normalised [0,1] fraction" — the most
    // common case and the convention used by SkySchedule.
    void  setCycleSpan(float s) noexcept { cycleSpan_ = std::isfinite(s) && s > 0.0f ? s : 1.0f; }
    float cycleSpan()     const noexcept { return cycleSpan_; }

    // ── Accessors ─────────────────────────────────────────────────────

    std::size_t size()  const noexcept { return keyframes_.size(); }
    bool        empty() const noexcept { return keyframes_.empty(); }
    const std::vector<MaterialKeyframe>& keyframes() const noexcept { return keyframes_; }

    // ── sample() ──────────────────────────────────────────────────────
    //
    // Evaluate the schedule at parametric time `t`. Pure, total, noexcept.
    //
    // ALGORITHM (segment lookup + eased lerp):
    //   1. Adjust `t` for loop mode (wrap or clamp to authored span).
    //   2. Binary-search for the first keyframe strictly after tSample (O(log N)).
    //   3. The live segment runs from `prev` (the keyframe before) to `next`
    //      (the one found). Compute local u = (tSample − prev.time) / segLen.
    //   4. Shape u via next.easeIn → eased_u ∈ [0,1].
    //   5. Return mix(prev.mat, next.mat, eased_u, mask).
    //
    // CYCLIC WRAP-SEGMENT:
    //   If `tSample > last.time` (after wrapping), we are in the gap between
    //   the last keyframe and the cycle endpoint (first.time + cycleSpan).
    //   Blend last.mat → first.mat using first.easeIn — semantically correct
    //   because the first keyframe is the *arrival* of this wrap segment.
    //
    // Cyclic wrapping uses a bounded floating-point remainder, including for
    // large or negative times; invalid times fall back to the first keyframe.
    //
    // `mask` restricts which Material sub-systems are interpolated; fields
    // outside the mask are taken verbatim from `prev.mat`. Defaults to All.
    //
    Material sample(float t, MixMask mask = MixMask::All) const noexcept {
        if (keyframes_.empty())        return Material{};
        if (keyframes_.size() == 1)    return keyframes_[0].mat;

        const float tFirst = keyframes_.front().time;
        const float tLast  = keyframes_.back().time;
        if (!std::isfinite(t) || !std::isfinite(tFirst) || !std::isfinite(tLast))
            return keyframes_.front().mat;

        float ts = t;

        if (loopMode_ == TimelineLoopMode::Cyclic) {
            if (!detail::wrapTimelineTime(t, tFirst, cycleSpan_, ts))
                return keyframes_.front().mat;
        } else {
            if (ts < tFirst) return keyframes_.front().mat;
            if (ts >= tLast)  return keyframes_.back().mat;
        }

        // Binary search: first keyframe strictly after ts.
        const auto it = std::upper_bound(
            keyframes_.begin(), keyframes_.end(), ts,
            [](float q, const MaterialKeyframe& k) { return q < k.time; });

        if (it == keyframes_.begin()) return keyframes_.front().mat;

        if (it == keyframes_.end()) {
            // Cyclic wrap-segment: ts ∈ (tLast, tFirst + cycleSpan_).
            // Blend the last keyframe back toward the first.
            const MaterialKeyframe& prev = keyframes_.back();
            const MaterialKeyframe& next = keyframes_.front();
            const float wrapEnd = tFirst + cycleSpan_;
            const float segLen  = wrapEnd - prev.time;
            const float u       = segLen > 0.0f ? (ts - prev.time) / segLen : 1.0f;
            return mix(prev.mat, next.mat,
                       detail::applyEase(next.easeIn, clamp01(u)),
                       mask);
        }

        const MaterialKeyframe& next = *it;
        const MaterialKeyframe& prev = *(it - 1);

        // Exact endpoint shortcuts preserve the bit-identity contract.
        if (ts <= prev.time) return prev.mat;
        if (ts >= next.time) return next.mat;

        const float segLen = next.time - prev.time;
        const float u      = segLen > 0.0f ? (ts - prev.time) / segLen : 1.0f;
        return mix(prev.mat, next.mat,
                   detail::applyEase(next.easeIn, clamp01(u)),
                   mask);
    }

private:
    std::vector<MaterialKeyframe> keyframes_{};
    TimelineLoopMode              loopMode_  = TimelineLoopMode::Clamp;
    float                         cycleSpan_ = 1.0f;

    static constexpr float clamp01(float v) noexcept {
        return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    }
};

// ─── blendTimelines ───────────────────────────────────────────────────────
//
// Evaluate both timelines at `t` and lerp the resulting Materials by
// `weight ∈ [0,1]`. Pure, noexcept.
//
// PATTERN — mood/event overlay without keyframe explosion:
//
//   const float wet = rainAccumulator.value();  // driven by weather sim
//   engine.setMaterial(id, blendTimelines(dryTimeline, wetTimeline, t, wet));
//
// This is the material analogue of `blendSchedules()` from SkySchedule.h —
// the same composable-mood pattern applied to surfaces instead of skies.
// A `base` timeline defines the normal surface state over time; a `modifier`
// timeline describes an alternate state; `weight` drives the blend between
// them without merging or exploding either timeline's keyframes.
//
//   weight = 0  → base.sample(t)     exactly
//   weight = 1  → modifier.sample(t) exactly
//
// P1 sentinel discipline: lerping Material{} with Material{} at any weight
// yields Material{} — all shader bypass gates remain hot.
//
// Optional `mask` restricts which sub-systems the blend affects; fields
// outside the mask come from base.sample(t) verbatim.
//
inline Material blendTimelines(const MaterialTimeline& base,
                                const MaterialTimeline& modifier,
                                float                   t,
                                float                   weight,
                                MixMask                 mask = MixMask::All) noexcept {
    const float w = weight < 0.0f ? 0.0f : (weight > 1.0f ? 1.0f : weight);
    if (w <= 0.0f) return base.sample(t, mask);
    if (w >= 1.0f) return modifier.sample(t, mask);
    return mix(base.sample(t, mask), modifier.sample(t, mask), w, mask);
}

}  // namespace mgfx::pbr
