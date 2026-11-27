#pragma once
//
// mgfx/pbr/LightRigTimeline.h — N-keyframe whole-rig lighting schedule
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — the scheduling hierarchy for lights
// ─────────────────────────────────────────────────────────────────────────────
//
// There are three levels of light scheduling in mGFX, each a superset
// of the one below:
//
//   LightMorph       — two LightDescriptor endpoints, one clock
//                      ("fade this spotlight in over 2 s")
//
//   LightTimeline    — N LightDescriptor keyframes, one clock
//                      ("single slot: deep-night → dawn → noon → dusk")
//
//   LightRigTimeline — N LightSourceRegistry keyframes, one clock
//                      ("whole 16-slot rig: night-exterior → day-exterior →
//                        interior-golden-hour, blending all slots atomically")
//
// `LightRigTimeline` is the top-level primitive: it sequences entire
// `LightSourceRegistry` states — all 16 slots simultaneously. Adjacent
// keyframe rigs are blended slot-by-slot via `blendRegistry()`, which calls
// `blendLight()` per slot. All invariants of `blendLight()` propagate:
//
//   * Kind-mismatch guard: if slot i has different kinds in rig A and rig B,
//     slot i in the blended result is always rig A's light. This makes
//     transitions between topologically similar rigs (e.g. two daytimeSun
//     variants) natural, and transitions between incompatible rigs obvious.
//
//   * Endpoint identity: sample(kf.time) == kf.rig bit-identically for every
//     authored keyframe (modulo kind-mismatch guard).
//
// The most natural use case is a circadian day-arc:
//
//   LightRigTimeline dayArc;
//   dayArc.add(0.00f, rig::moonlitNight(),         EaseCurve::SmoothStep,  "night");
//   dayArc.add(0.25f, rig::daytimeSun(dawnDir),    EaseCurve::EaseOut,     "dawn");
//   dayArc.add(0.50f, rig::daytimeSun(noonDir),    EaseCurve::SmoothStep,  "noon");
//   dayArc.add(0.75f, rig::daytimeSun(duskDir),    EaseCurve::EaseIn,      "dusk");
//   dayArc.setCycleSpan(1.0f);
//   dayArc.setLoopMode(TimelineLoopMode::Cyclic);
//
//   // Per-frame:
//   dayT = std::fmod(worldTime / kDayLength, 1.0f);
//   engine.setLights(dayArc.sample(dayT));
//
// ─────────────────────────────────────────────────────────────────────────────
// RELATIONSHIP TO blendRegistry()
// ─────────────────────────────────────────────────────────────────────────────
//
// `blendRegistry(a, b, t)` is the rig-level analogue of `blendLight(a, b, t)`:
// it iterates all 16 slots and calls `blendLight()` per slot. The resulting
// `activeCount` is the maximum of the two source counts — this prevents
// lights that are fading in (present in B but not A) from going dark
// prematurely while their `kind == None` partner slot is still active in A.
//
// ─────────────────────────────────────────────────────────────────────────────
// PARAMETRIC T — caller-defined unit
// ─────────────────────────────────────────────────────────────────────────────
//
//   cycleSpan = 86400.0f, keyframes at {0, 21600, 43200, 64800}
//   → 24-hour day cycle; keyframe times are wall-clock seconds of the day
//
//   cycleSpan = 1.0f, keyframes at {0.0, 0.33, 0.67}
//   → normalised three-beat arc (matches SkySchedule / MaterialTimeline convention)
//
// ─────────────────────────────────────────────────────────────────────────────
// CONTRACT
// ─────────────────────────────────────────────────────────────────────────────
//
//   1. Empty schedule   → sample(t) == LightSourceRegistry{} for all t.
//   2. Single keyframe  → sample(t) == that keyframe's rig for all t.
//   3. Exact time match → sample(kf.time) == kf.rig bit-identically.
//   4. Kind-mismatch    → propagated from blendLight() per slot.
//   5. Clamp outside    → sample(t ≤ first.time) == first.rig verbatim.
//                         sample(t ≥ last.time)  == last.rig  verbatim.
//   6. Cyclic wrap      → sample at wrap midpoint blends last and first rigs.
//   7. Determinism      → pure float math, no globals, no RNG.
//
// ─────────────────────────────────────────────────────────────────────────────
//
// References:
//   mgfx/pbr/LightTimeline.h    — per-slot analogue; same architectural pattern
//   mgfx/pbr/MaterialTimeline.h — material analogue; source of TimelineLoopMode
//   mgfx/pbr/LightMorph.h       — blendLight() — the per-slot blend primitive
//   mgfx/pbr/LightRig.h         — preset rig factories; natural keyframe values
//
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "LightMorph.h"        // blendLight, LightDescriptor, EaseCurve, detail::
#include "MaterialTimeline.h"  // TimelineLoopMode (shared scheduling vocabulary)

namespace mgfx::pbr {

// ─── blendRegistry ────────────────────────────────────────────────────────────
//
// Slot-wise linear blend of two LightSourceRegistry states. Calls blendLight()
// per slot — all blendLight() invariants (kind-mismatch guard, NLERP guard,
// endpoint identity) propagate automatically to the rig blend.
//
// activeCount is the max of the two sources: as one rig fades in, its
// formerly-None slots become active; taking the max keeps the renderer
// from treating them as inactive until the transition completes.
//
inline LightSourceRegistry blendRegistry(const LightSourceRegistry& a,
                                          const LightSourceRegistry& b,
                                          float t) {
    const float u = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    LightSourceRegistry r;
    for (std::size_t i = 0; i < kMaxLightSlots; ++i)
        r.slots[i] = blendLight(a.slots[i], b.slots[i], u);
    r.activeCount = a.activeCount > b.activeCount ? a.activeCount : b.activeCount;
    return r;
}

// ─── LightRigKeyframe ─────────────────────────────────────────────────────────
//
// One stop in a whole-rig animation schedule. `time` is in the caller's
// parametric units (seconds, normalised fraction, or any monotone scalar).
//
// `easeIn` shapes the segment that *ends* at this keyframe. In Clamp mode
// the first keyframe's easeIn is unused; in Cyclic mode it shapes the
// wrap-segment (last → first).
//
// `name` is purely for debug / preset bookkeeping — sample() never reads it.
//
struct LightRigKeyframe {
    float               time   = 0.0f;
    LightSourceRegistry rig{};
    EaseCurve           easeIn = EaseCurve::SmoothStep;
    std::string         name{};
};

// ─── LightRigTimeline ─────────────────────────────────────────────────────────
//
// Pure value type — copy/move freely, store in std::vector, embed in scene
// node payloads. No virtual methods, no opaque heap state. One per animated
// lighting scenario; tick externally and pass sample() result to the engine.
//
//   LightRigTimeline dayArc;
//   dayArc.add(0.00f, rig::moonlitNight(),       EaseCurve::SmoothStep, "night");
//   dayArc.add(0.25f, rig::daytimeSun(dawnDir),  EaseCurve::EaseOut,    "dawn");
//   dayArc.add(0.50f, rig::daytimeSun(noonDir),  EaseCurve::SmoothStep, "noon");
//   dayArc.add(0.75f, rig::daytimeSun(duskDir),  EaseCurve::EaseIn,     "dusk");
//   dayArc.setCycleSpan(1.0f);
//   dayArc.setLoopMode(TimelineLoopMode::Cyclic);
//
//   // Per-frame:
//   engine.setLights(dayArc.sample(dayFraction));
//
class LightRigTimeline {
public:
    LightRigTimeline() = default;

    // ── Keyframe authoring ────────────────────────────────────────────

    // Append a keyframe at `time`. Inserts in sorted position so calls
    // may arrive in any order. Duplicate times are inserted after existing
    // keyframes at the same time (stable ordering; last-added wins at
    // exact-match queries via the right-side upper_bound anchor).
    void add(float time, const LightSourceRegistry& rig,
             EaseCurve easeIn = EaseCurve::SmoothStep,
             std::string name = {}) {
        detail::requireFiniteTimelineTime(time);
        LightRigKeyframe kf;
        kf.time   = time;
        kf.rig    = rig;
        kf.easeIn = easeIn;
        kf.name   = std::move(name);
        const auto pos = std::upper_bound(
            keyframes_.begin(), keyframes_.end(), time,
            [](float t, const LightRigKeyframe& k) { return t < k.time; });
        keyframes_.insert(pos, std::move(kf));
    }

    // Validate before replacing; retain input order among duplicate times.
    void setKeyframes(std::vector<LightRigKeyframe> ks) {
        for (const auto& key : ks) detail::requireFiniteTimelineTime(key.time);
        std::stable_sort(ks.begin(), ks.end(),
            [](const LightRigKeyframe& a, const LightRigKeyframe& b) {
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
    const std::vector<LightRigKeyframe>& keyframes() const noexcept { return keyframes_; }

    // ── sample() ──────────────────────────────────────────────────────
    //
    // Evaluate at `t`; copying descriptor labels may allocate and throw.
    //
    // ALGORITHM (segment lookup + eased slot-wise blend):
    //   1. Adjust `t` for loop mode (wrap or clamp to authored span).
    //   2. Binary-search for the first keyframe strictly after tSample (O(log N)).
    //   3. The live segment runs from `prev` to `next`. Compute local
    //      u = (tSample − prev.time) / segLen.
    //   4. Shape u via next.easeIn → eased_u ∈ [0,1].
    //   5. Return blendRegistry(prev.rig, next.rig, eased_u).
    //
    // CYCLIC WRAP-SEGMENT:
    //   If `tSample > last.time` (after wrapping), we are in the gap between
    //   the last keyframe and the cycle endpoint (first.time + cycleSpan).
    //   Blend last.rig → first.rig using first.easeIn.
    //
    LightSourceRegistry sample(float t) const {
        if (keyframes_.empty())     return LightSourceRegistry{};
        if (keyframes_.size() == 1) return keyframes_[0].rig;

        const float tFirst = keyframes_.front().time;
        const float tLast  = keyframes_.back().time;
        if (!std::isfinite(t) || !std::isfinite(tFirst) || !std::isfinite(tLast))
            return keyframes_.front().rig;

        float ts = t;

        if (loopMode_ == TimelineLoopMode::Cyclic) {
            if (!detail::wrapTimelineTime(t, tFirst, cycleSpan_, ts))
                return keyframes_.front().rig;
        } else {
            if (ts < tFirst) return keyframes_.front().rig;
            if (ts >= tLast)  return keyframes_.back().rig;
        }

        const auto it = std::upper_bound(
            keyframes_.begin(), keyframes_.end(), ts,
            [](float q, const LightRigKeyframe& k) { return q < k.time; });

        if (it == keyframes_.begin()) return keyframes_.front().rig;

        if (it == keyframes_.end()) {
            // Cyclic wrap-segment: ts ∈ (tLast, tFirst + cycleSpan_).
            const LightRigKeyframe& prev = keyframes_.back();
            const LightRigKeyframe& next = keyframes_.front();
            const float wrapEnd = tFirst + cycleSpan_;
            const float segLen  = wrapEnd - prev.time;
            const float u       = segLen > 0.0f ? (ts - prev.time) / segLen : 1.0f;
            return blendRegistry(prev.rig, next.rig,
                                 detail::applyEase(next.easeIn, clamp01(u)));
        }

        const LightRigKeyframe& next = *it;
        const LightRigKeyframe& prev = *(it - 1);

        if (ts <= prev.time) return prev.rig;
        if (ts >= next.time) return next.rig;

        const float segLen = next.time - prev.time;
        const float u      = segLen > 0.0f ? (ts - prev.time) / segLen : 1.0f;
        return blendRegistry(prev.rig, next.rig,
                             detail::applyEase(next.easeIn, clamp01(u)));
    }

private:
    std::vector<LightRigKeyframe> keyframes_{};
    TimelineLoopMode              loopMode_  = TimelineLoopMode::Clamp;
    float                         cycleSpan_ = 1.0f;

    static constexpr float clamp01(float v) noexcept {
        return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    }
};

// ─── blendRigTimelines ────────────────────────────────────────────────────────
//
// Evaluate both timelines at `t` and blend the resulting LightSourceRegistry
// states by `weight ∈ [0,1]`. Descriptor copies may allocate and throw.
//
// PATTERN — rig-level mood overlay:
//
//   const float stormW = weather.stormIntensity();
//   engine.setLights(blendRigTimelines(clearDayArc, stormArc, t, stormW));
//
//   weight = 0 → base.sample(t)     exactly
//   weight = 1 → modifier.sample(t) exactly
//
// This is the rig-level analogue of `blendTimelines()` in LightTimeline.h.
// Combining with a MaterialTimeline + blendTimelines() lets you orchestrate
// weather changes in both lighting and surface wetness/mud through one `t`.
//
inline LightSourceRegistry blendRigTimelines(const LightRigTimeline& base,
                                              const LightRigTimeline& modifier,
                                              float                   t,
                                              float                   weight) {
    const float w = weight < 0.0f ? 0.0f : (weight > 1.0f ? 1.0f : weight);
    if (w <= 0.0f) return base.sample(t);
    if (w >= 1.0f) return modifier.sample(t);
    return blendRegistry(base.sample(t), modifier.sample(t), w);
}

}  // namespace mgfx::pbr
