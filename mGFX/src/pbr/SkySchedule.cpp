// mgfx/src/pbr/SkySchedule.cpp — N-keyframe atmosphere schedule + presets.
//
// Implementation rides on `blendAtmosphere` (Atmosphere.h) for the per-
// segment blend, which already handles every animatable Atmosphere field
// (tints, scalars, slerp on the galactic band normal). The schedule's only
// jobs are: keep the keyframe vector sorted, find the bracketing pair for
// a given `t`, ease the local-segment parameter, and apply the loop policy.
//
#include "mgfx/pbr/SkySchedule.h"

#include <algorithm>
#include <cmath>

namespace mgfx::pbr {

// ─── Shared easing primitive ──────────────────────────────────────────────
// Public definition — the math, rationale, and saturation policy are
// documented at the declaration in `SkySchedule.h::easeCurve`. Co-located
// with the scheduler implementation rather than its own TU because every
// SkyEasing user lives in this pbr/ neighbourhood (SkySchedule, SkyEvent,
// any future timeline driver) and a fresh translation unit just to host
// a 6-line pure function is more ceremony than the simplification buys.
float easeCurve(float u, SkyEasing e) noexcept {
    if (u <= 0.0f) return 0.0f;
    if (u >= 1.0f) return 1.0f;
    switch (e) {
        case SkyEasing::Linear:     return u;
        case SkyEasing::Smoothstep: return u * u * (3.0f - 2.0f * u);
        case SkyEasing::Cosine:
        default:                    return 0.5f - 0.5f * std::cos(3.14159265358979323846f * u);
    }
}

namespace {

// Wrap a parametric `t` into [0, span). Robust to negative inputs and
// arbitrary positive spans. `span` is required > 0.
float wrap(float t, float span) noexcept {
    const float r = std::fmod(t, span);
    return r < 0.0f ? r + span : r;
}

}  // anonymous namespace

void SkySchedule::add(float time, const Atmosphere& a,
                       SkyEasing easeIn, std::string name) {
    SkyKeyframe kf;
    kf.time       = time;
    kf.atmosphere = a;
    kf.easeIn     = easeIn;
    kf.name       = std::move(name);

    // Keep sorted by time — the sample path needs a monotone sequence.
    auto it = std::upper_bound(keyframes_.begin(), keyframes_.end(), kf,
        [](const SkyKeyframe& lhs, const SkyKeyframe& rhs) {
            return lhs.time < rhs.time;
        });
    keyframes_.insert(it, std::move(kf));
}

void SkySchedule::setKeyframes(std::vector<SkyKeyframe> ks) {
    std::stable_sort(ks.begin(), ks.end(),
        [](const SkyKeyframe& lhs, const SkyKeyframe& rhs) {
            return lhs.time < rhs.time;
        });
    keyframes_ = std::move(ks);
}

Atmosphere SkySchedule::sample(float t) const noexcept {
    if (keyframes_.empty()) {
        return Atmosphere{};                           // P1 sentinel default
    }
    if (keyframes_.size() == 1) {
        return keyframes_.front().atmosphere;          // verbatim — no blend
    }

    const SkyKeyframe& first = keyframes_.front();
    const SkyKeyframe& last  = keyframes_.back();

    // ─── Out-of-span handling ───────────────────────────────────────────
    if (loopMode_ == SkyLoopMode::Clamp) {
        if (t <= first.time) return first.atmosphere;
        if (t >= last.time)  return last.atmosphere;
    } else {
        // Cyclic. Wrap into a normalized parameter that runs from
        // `first.time` for one full `cycleSpan_`. The wrap segment
        // itself (last → first) is treated as a regular segment whose
        // duration is `cycleSpan_ - (last.time - first.time)`.
        const float span = cycleSpan_;
        // Lift t into a "phase relative to first.time", then wrap.
        const float phase = wrap(t - first.time, span);
        t = first.time + phase;
        // After wrapping, `t` is in [first.time, first.time + span). If
        // it lands in the wrap segment (after last.time), the search
        // below will return the wrap pair (last, first).
    }

    // ─── Locate the bracketing pair (prev, next) ────────────────────────
    // upper_bound returns the first keyframe with time strictly > t. The
    // segment we want is [prev=upper-1, next=upper] for t < last.time.
    auto upper = std::upper_bound(keyframes_.begin(), keyframes_.end(), t,
        [](float key, const SkyKeyframe& kf) { return key < kf.time; });

    if (upper == keyframes_.begin()) {
        // t == first.time exactly (clamped path) or fell in the cyclic
        // pre-first slice that maps to the wrap segment with prev=last.
        if (loopMode_ == SkyLoopMode::Cyclic) {
            // Wrap segment: prev = last, next = first. Local u runs over
            // the wrap interval.
            const float wrapStart = last.time;
            const float wrapEnd   = first.time + cycleSpan_;
            const float dur       = wrapEnd - wrapStart;
            const float u   = dur > 1e-9f
                                ? (t + cycleSpan_ - wrapStart) / dur
                                : 0.0f;
            const float eu  = easeCurve(u, first.easeIn);
            return blendAtmosphere(last.atmosphere, first.atmosphere, eu);
        }
        return first.atmosphere;
    }
    if (upper == keyframes_.end()) {
        // t lies past the last authored keyframe (only reachable in
        // Cyclic mode — Clamp returned earlier). Wrap pair: prev = last,
        // next = first.
        const float wrapStart = last.time;
        const float wrapEnd   = first.time + cycleSpan_;
        const float dur       = wrapEnd - wrapStart;
        const float u   = dur > 1e-9f ? (t - wrapStart) / dur : 0.0f;
        const float eu  = easeCurve(u, first.easeIn);
        return blendAtmosphere(last.atmosphere, first.atmosphere, eu);
    }

    const SkyKeyframe& next = *upper;
    const SkyKeyframe& prev = *(upper - 1);
    const float dur = next.time - prev.time;
    if (dur <= 1e-9f) {
        // Degenerate co-located keyframes — return the "next" as the
        // tiebreaker; matches the upper_bound semantics of "first beyond t".
        return next.atmosphere;
    }
    const float u  = (t - prev.time) / dur;
    const float eu = easeCurve(u, next.easeIn);
    return blendAtmosphere(prev.atmosphere, next.atmosphere, eu);
}

Atmosphere blendSchedules(const SkySchedule& base,
                           const SkySchedule& modifier,
                           float              t,
                           float              weight) noexcept {
    const float w = weight < 0.0f ? 0.0f : (weight > 1.0f ? 1.0f : weight);
    return blendAtmosphere(base.sample(t), modifier.sample(t), w);
}

// ─────────────────────────────────────────────────────────────────────────
// Built-in presets
// ─────────────────────────────────────────────────────────────────────────
//
// Atmosphere field choices below are aesthetic — all tints are linear sRGB
// and were calibrated against the analytical-sky gradient on a default
// 1440p exposure. The numeric values are intentionally inline (rather
// than constexpr globals) so a future preset author can read one preset
// top-to-bottom and understand the day's mood without cross-referencing
// a separate constants table.

namespace {

// A "deep night" snapshot — the shared base for every nocturnal preset.
Atmosphere deepNight() noexcept {
    Atmosphere a;
    a.horizonTint     = mgfx::math::vec3(0.04f, 0.05f, 0.10f);
    a.zenithTint      = mgfx::math::vec3(0.01f, 0.01f, 0.04f);
    a.groundTint      = mgfx::math::vec3(0.02f, 0.02f, 0.03f);
    a.worldRadiance   = 0.35f;
    a.starDensity     = 0.45f;
    a.starBrightness  = 1.0f;
    a.starTwinkleRate = 0.5f;
    a.galacticStrength = 0.55f;
    return a;
}

}  // anonymous namespace

SkySchedule earthDayCycle() {
    SkySchedule s;
    s.setLoopMode(SkyLoopMode::Cyclic);
    s.setCycleSpan(1.0f);

    // 0.00 — midnight: deep blue-black with stars + galactic band.
    {
        Atmosphere a;
        a.horizonTint      = mgfx::math::vec3(0.05f, 0.07f, 0.13f);
        a.zenithTint       = mgfx::math::vec3(0.01f, 0.02f, 0.05f);
        a.groundTint       = mgfx::math::vec3(0.02f, 0.02f, 0.03f);
        a.worldRadiance    = 0.40f;
        a.starDensity      = 0.40f;
        a.starBrightness   = 1.0f;
        a.starTwinkleRate  = 0.40f;
        a.galacticStrength = 0.50f;
        s.add(0.00f, a, SkyEasing::Cosine, "midnight");
    }
    // 0.20 — pre-dawn: cool blue, faint stars, no galactic core.
    {
        Atmosphere a;
        a.horizonTint     = mgfx::math::vec3(0.18f, 0.25f, 0.42f);
        a.zenithTint      = mgfx::math::vec3(0.05f, 0.10f, 0.25f);
        a.groundTint      = mgfx::math::vec3(0.05f, 0.06f, 0.09f);
        a.worldRadiance   = 0.85f;
        a.starDensity     = 0.10f;
        a.starBrightness  = 0.40f;
        s.add(0.20f, a, SkyEasing::Smoothstep, "pre_dawn");
    }
    // 0.25 — sunrise: warm horizon, cool zenith, ramping radiance.
    {
        Atmosphere a;
        a.horizonTint   = mgfx::math::vec3(0.95f, 0.55f, 0.30f);
        a.zenithTint    = mgfx::math::vec3(0.30f, 0.45f, 0.78f);
        a.groundTint    = mgfx::math::vec3(0.25f, 0.18f, 0.12f);
        a.worldRadiance = 2.50f;
        s.add(0.25f, a, SkyEasing::Cosine, "sunrise");
    }
    // 0.30 — golden hour: warm pale gold horizon, soft zenith.
    {
        Atmosphere a;
        a.horizonTint   = mgfx::math::vec3(0.98f, 0.78f, 0.45f);
        a.zenithTint    = mgfx::math::vec3(0.45f, 0.62f, 0.85f);
        a.groundTint    = mgfx::math::vec3(0.40f, 0.30f, 0.20f);
        a.worldRadiance = 4.00f;
        s.add(0.30f, a, SkyEasing::Cosine, "golden_hour");
    }
    // 0.50 — high noon: pale horizon, deep blue zenith, full HDR.
    {
        Atmosphere a;       // Atmosphere{} default, slightly brightened
        a.horizonTint   = mgfx::math::vec3(0.82f, 0.88f, 0.95f);
        a.zenithTint    = mgfx::math::vec3(0.20f, 0.45f, 0.85f);
        a.groundTint    = mgfx::math::vec3(0.18f, 0.16f, 0.13f);
        a.worldRadiance = 9.50f;
        s.add(0.50f, a, SkyEasing::Cosine, "noon");
    }
    // 0.70 — late afternoon: warm but high.
    {
        Atmosphere a;
        a.horizonTint   = mgfx::math::vec3(0.95f, 0.78f, 0.55f);
        a.zenithTint    = mgfx::math::vec3(0.30f, 0.50f, 0.80f);
        a.groundTint    = mgfx::math::vec3(0.30f, 0.22f, 0.15f);
        a.worldRadiance = 5.00f;
        s.add(0.70f, a, SkyEasing::Cosine, "late_afternoon");
    }
    // 0.75 — sunset: reds + violets, declining radiance.
    {
        Atmosphere a;
        a.horizonTint   = mgfx::math::vec3(0.90f, 0.30f, 0.35f);
        a.zenithTint    = mgfx::math::vec3(0.18f, 0.15f, 0.45f);
        a.groundTint    = mgfx::math::vec3(0.20f, 0.10f, 0.12f);
        a.worldRadiance = 2.20f;
        s.add(0.75f, a, SkyEasing::Cosine, "sunset");
    }
    // 0.85 — twilight: violet-blue zenith, deep horizon, stars beginning.
    {
        Atmosphere a;
        a.horizonTint     = mgfx::math::vec3(0.18f, 0.13f, 0.38f);
        a.zenithTint      = mgfx::math::vec3(0.04f, 0.05f, 0.18f);
        a.groundTint      = mgfx::math::vec3(0.06f, 0.05f, 0.10f);
        a.worldRadiance   = 0.90f;
        a.starDensity     = 0.20f;
        a.starBrightness  = 0.70f;
        a.galacticStrength = 0.20f;
        s.add(0.85f, a, SkyEasing::Smoothstep, "twilight");
    }
    return s;
}

SkySchedule bloodMoonNight() {
    SkySchedule s;
    s.setLoopMode(SkyLoopMode::Cyclic);
    s.setCycleSpan(1.0f);

    // The "blood moon" beats: deep crimson midnight that pulses through a
    // dimmer pre-dawn and back. Designed to be cycled on a long period
    // (e.g. 20 game-seconds per `cycleSpan`) so the breathing is felt
    // rather than seen as a flicker.
    {
        Atmosphere a       = deepNight();
        a.horizonTint      = mgfx::math::vec3(0.55f, 0.07f, 0.07f);
        a.zenithTint       = mgfx::math::vec3(0.18f, 0.02f, 0.02f);
        a.groundTint       = mgfx::math::vec3(0.08f, 0.02f, 0.02f);
        a.worldRadiance    = 0.60f;
        a.starBrightness   = 0.50f;
        a.galacticStrength = 0.20f;
        a.galacticTint     = mgfx::math::vec3(0.85f, 0.40f, 0.40f);
        s.add(0.00f, a, SkyEasing::Cosine, "blood_apex");
    }
    {
        Atmosphere a       = deepNight();
        a.horizonTint      = mgfx::math::vec3(0.30f, 0.04f, 0.06f);
        a.zenithTint       = mgfx::math::vec3(0.07f, 0.01f, 0.02f);
        a.worldRadiance    = 0.30f;
        a.starBrightness   = 1.00f;
        a.galacticStrength = 0.55f;
        a.galacticTint     = mgfx::math::vec3(0.85f, 0.55f, 0.55f);
        s.add(0.50f, a, SkyEasing::Smoothstep, "blood_lull");
    }
    return s;
}

SkySchedule auroraNight() {
    SkySchedule s;
    s.setLoopMode(SkyLoopMode::Cyclic);
    s.setCycleSpan(1.0f);

    {
        Atmosphere a        = deepNight();
        a.auroraStrength    = 0.85f;
        a.auroraTint        = mgfx::math::vec3(0.20f, 1.00f, 0.50f);  // emerald
        a.auroraBandWidth   = 0.30f;
        s.add(0.00f, a, SkyEasing::Cosine, "aurora_emerald");
    }
    {
        Atmosphere a        = deepNight();
        a.auroraStrength    = 0.70f;
        a.auroraTint        = mgfx::math::vec3(0.55f, 0.30f, 0.95f);  // violet
        a.auroraBandWidth   = 0.18f;
        s.add(0.50f, a, SkyEasing::Smoothstep, "aurora_violet");
    }
    return s;
}

SkySchedule polarDayCycle() {
    SkySchedule s;
    s.setLoopMode(SkyLoopMode::Cyclic);
    s.setCycleSpan(1.0f);

    // High-latitude summer: the sun never fully drops below the horizon.
    // Midnight is still bright, but with a long warm grazing-light band.
    {
        Atmosphere a;
        a.horizonTint      = mgfx::math::vec3(0.96f, 0.74f, 0.48f);
        a.zenithTint       = mgfx::math::vec3(0.24f, 0.42f, 0.78f);
        a.groundTint       = mgfx::math::vec3(0.18f, 0.16f, 0.12f);
        a.worldRadiance    = 2.80f;
        a.vignette         = 0.08f;
        a.starDensity      = 0.0f;
        a.starBrightness   = 0.0f;
        a.starTwinkleRate  = 0.0f;
        a.auroraStrength   = 0.0f;
        a.galacticStrength = 0.0f;
        s.add(0.00f, a, SkyEasing::Cosine, "midnight_sun");
    }
    {
        Atmosphere a;
        a.horizonTint      = mgfx::math::vec3(0.98f, 0.82f, 0.55f);
        a.zenithTint       = mgfx::math::vec3(0.32f, 0.55f, 0.86f);
        a.groundTint       = mgfx::math::vec3(0.24f, 0.20f, 0.14f);
        a.worldRadiance    = 4.20f;
        a.vignette         = 0.06f;
        a.starDensity      = 0.0f;
        a.starBrightness   = 0.0f;
        a.starTwinkleRate  = 0.0f;
        a.auroraStrength   = 0.0f;
        a.galacticStrength = 0.0f;
        s.add(0.18f, a, SkyEasing::Smoothstep, "low_sunrise");
    }
    {
        Atmosphere a;
        a.horizonTint      = mgfx::math::vec3(0.88f, 0.92f, 0.98f);
        a.zenithTint       = mgfx::math::vec3(0.28f, 0.58f, 0.94f);
        a.groundTint       = mgfx::math::vec3(0.20f, 0.18f, 0.14f);
        a.worldRadiance    = 7.80f;
        a.vignette         = 0.03f;
        a.starDensity      = 0.0f;
        a.starBrightness   = 0.0f;
        a.starTwinkleRate  = 0.0f;
        a.auroraStrength   = 0.0f;
        a.galacticStrength = 0.0f;
        s.add(0.38f, a, SkyEasing::Cosine, "noon");
    }
    {
        Atmosphere a;
        a.horizonTint      = mgfx::math::vec3(0.92f, 0.95f, 0.99f);
        a.zenithTint       = mgfx::math::vec3(0.34f, 0.60f, 0.92f);
        a.groundTint       = mgfx::math::vec3(0.22f, 0.19f, 0.15f);
        a.worldRadiance    = 7.10f;
        a.vignette         = 0.03f;
        a.starDensity      = 0.0f;
        a.starBrightness   = 0.0f;
        a.starTwinkleRate  = 0.0f;
        a.auroraStrength   = 0.0f;
        a.galacticStrength = 0.0f;
        s.add(0.55f, a, SkyEasing::Cosine, "high_afternoon");
    }
    {
        Atmosphere a;
        a.horizonTint      = mgfx::math::vec3(0.99f, 0.80f, 0.50f);
        a.zenithTint       = mgfx::math::vec3(0.30f, 0.48f, 0.80f);
        a.groundTint       = mgfx::math::vec3(0.24f, 0.18f, 0.13f);
        a.worldRadiance    = 4.60f;
        a.vignette         = 0.06f;
        a.starDensity      = 0.0f;
        a.starBrightness   = 0.0f;
        a.starTwinkleRate  = 0.0f;
        a.auroraStrength   = 0.0f;
        a.galacticStrength = 0.0f;
        s.add(0.78f, a, SkyEasing::Smoothstep, "long_evening");
    }
    return s;
}

SkySchedule overcastModifier() {
    SkySchedule s;
    s.setLoopMode(SkyLoopMode::Cyclic);
    s.setCycleSpan(1.0f);

    // Single-keyframe schedule. sample(t) returns the same atmosphere for
    // every t — exactly the pointwise-overlay behaviour we want. The
    // composition function lerps base.sample(t) against this single mood
    // by `weight`, so a slider drives "sunny → overcast" without
    // touching the base day at all.
    Atmosphere a;
    a.horizonTint      = mgfx::math::vec3(0.55f, 0.55f, 0.58f);
    a.zenithTint       = mgfx::math::vec3(0.40f, 0.42f, 0.46f);
    a.groundTint       = mgfx::math::vec3(0.20f, 0.20f, 0.22f);
    a.worldRadiance    = 1.20f;
    a.starDensity      = 0.0f;
    a.starBrightness   = 0.0f;
    a.starTwinkleRate  = 0.0f;
    a.auroraStrength   = 0.0f;
    a.galacticStrength = 0.0f;
    s.add(0.0f, a, SkyEasing::Linear, "overcast");
    return s;
}

SkySchedule stormFrontModifier() {
    SkySchedule s;
    s.setLoopMode(SkyLoopMode::Cyclic);
    s.setCycleSpan(1.0f);

    // Single-keyframe pointwise overlay, authored darker and more dramatic
    // than overcastModifier. The slight green bias in the zenith reads as
    // charged thunderhead light rather than neutral cloud cover.
    Atmosphere a;
    a.horizonTint      = mgfx::math::vec3(0.34f, 0.36f, 0.38f);
    a.zenithTint       = mgfx::math::vec3(0.22f, 0.26f, 0.24f);
    a.groundTint       = mgfx::math::vec3(0.12f, 0.12f, 0.13f);
    a.worldRadiance    = 0.78f;
    a.vignette         = 0.28f;
    a.pulse            = 0.0f;
    a.starDensity      = 0.0f;
    a.starBrightness   = 0.0f;
    a.starTwinkleRate  = 0.0f;
    a.auroraStrength   = 0.0f;
    a.galacticStrength = 0.0f;
    s.add(0.0f, a, SkyEasing::Linear, "storm_front");
    return s;
}

}  // namespace mgfx::pbr
