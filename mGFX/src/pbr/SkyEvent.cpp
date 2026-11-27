// mgfx/src/pbr/SkyEvent.cpp — transient sky perturbations + presets.
//
// The envelope is a piecewise function of (now - startTime), evaluated by
// `skyEventWeight`. Composition rides on `blendAtmosphere(base, peak, w)`
// — the same primitive `SkySchedule` uses for keyframe interpolation, so
// the per-field semantics (slerp on band normal, lerp on tints and
// scalars) are inherited verbatim.
//
#include "mgfx/pbr/SkyEvent.h"

namespace mgfx::pbr {

// `easeCurve` is the shared shape vocabulary across the timeline neighbourhood
// (SkySchedule, SkyEvent, any future driver). Declared in SkySchedule.h,
// defined in SkySchedule.cpp — see the declaration for the curve math and
// rationale. The promotion happened the moment a second non-trivial caller
// appeared in this file; before that, duplicating four lines was cheaper
// than the indirection (P11 — no abstraction without two callers).

float skyEventWeight(const SkyEvent& e, float now) noexcept {
    // Total duration is `fadeIn + peakHold + fadeOut`. A degenerate event
    // (all zero) collapses to a single instantaneous boundary at startTime
    // with zero measure — weight 0 everywhere. P1 sentinel.
    const float fin  = e.fadeIn  > 0.0f ? e.fadeIn  : 0.0f;
    const float hold = e.peakHold > 0.0f ? e.peakHold : 0.0f;
    const float fout = e.fadeOut > 0.0f ? e.fadeOut : 0.0f;
    const float total = fin + hold + fout;
    if (total <= 0.0f) {
        return 0.0f;
    }

    const float local = now - e.startTime;
    if (local < 0.0f || local >= total) {
        return 0.0f;
    }

    // Piecewise: fadeIn slice → peakHold slice → fadeOut slice.
    if (fin > 0.0f && local < fin) {
        // fin > 0 here because local < fin and local > 0 → fin > 0.
        const float u = local / fin;
        return easeCurve(u, e.envelopeIn);
    }
    const float afterIn = local - fin;
    if (afterIn < hold) {
        return 1.0f;
    }
    // fadeOut slice. Because total > 0 and local < total and afterIn >= hold,
    // we have afterOut = local - fin - hold ∈ [0, fout). fout > 0 in this branch
    // (otherwise the earlier `local >= total` check would have triggered).
    const float afterHold = afterIn - hold;
    const float u = afterHold / fout;
    return 1.0f - easeCurve(u, e.envelopeOut);
}

Atmosphere applySkyEvent(const Atmosphere& base,
                          const SkyEvent&   e,
                          float             now) noexcept {
    const float w = skyEventWeight(e, now);
    // Zero-weight short-circuit: blendAtmosphere(base, *, 0) already
    // returns `base` bit-identically by construction, but we still pay
    // the per-field copies. The early return drops that to a cheap
    // pass-through and makes the P1 invariant a one-line read.
    if (w <= 0.0f) {
        return base;
    }
    return blendAtmosphere(base, e.peak, w);
}

Atmosphere applySkyEvents(const Atmosphere&             base,
                           const std::vector<SkyEvent>& events,
                           float                         now) noexcept {
    Atmosphere acc = base;
    for (const auto& e : events) {
        acc = applySkyEvent(acc, e, now);
    }
    return acc;
}

// ─────────────────────────────────────────────────────────────────────────
// Built-in event factories
// ─────────────────────────────────────────────────────────────────────────
//
// Each factory authors:
//   * the envelope split (fadeIn / peakHold / fadeOut fractions of total)
//   * the easing shapes on either side
//   * the `peak` Atmosphere — the apex look the event ramps toward
//
// Negative or zero `totalDuration` collapses to a no-op event (all zero
// slices), inheriting the sentinel-zero weight contract. Callers passing
// a negative duration explicitly are likely catching a bug; we don't
// assert because P10's "validators are real release-build code paths"
// guidance reserves asserts for invariants, not authoring mistakes.
//
// Numeric values inline (rather than file-scope constants) so a future
// preset author can read one factory top-to-bottom and see both the
// envelope tempo and the apex mood without cross-referencing a table.

SkyEvent lightningFlashEvent(float startTime, float totalDuration) {
    const float d = totalDuration > 0.0f ? totalDuration : 0.0f;
    SkyEvent e;
    e.startTime = startTime;
    // Sharp 3% snap, 2% peak hold, 95% slow decay — the signature curve
    // of a lightning strike afterglow.
    e.fadeIn      = 0.03f * d;
    e.peakHold    = 0.02f * d;
    e.fadeOut     = 0.95f * d;
    // Linear in (instantaneous snap reads as a hard pop), cosine out
    // (long perceptual decay tail).
    e.envelopeIn  = SkyEasing::Linear;
    e.envelopeOut = SkyEasing::Cosine;
    // Peak: near-white horizon flash, washed zenith, no stars (HDR
    // lift floods the celestial pinpoints out). worldRadiance pushed
    // into the auto-exposure roll-off so the tonemap sells the
    // brightness rather than the geometry of the gradient.
    e.peak.horizonTint     = math::vec3(1.00f, 1.00f, 0.96f);
    e.peak.zenithTint      = math::vec3(0.85f, 0.88f, 0.95f);
    e.peak.groundTint      = math::vec3(0.45f, 0.45f, 0.50f);
    e.peak.worldRadiance   = 12.0f;
    e.peak.starDensity     = 0.0f;
    e.peak.starBrightness  = 0.0f;
    e.peak.auroraStrength  = 0.0f;
    e.peak.galacticStrength = 0.0f;
    e.name = "lightning_flash";
    return e;
}

SkyEvent solarEclipseEvent(float startTime, float totalDuration) {
    const float d = totalDuration > 0.0f ? totalDuration : 0.0f;
    SkyEvent e;
    e.startTime = startTime;
    // Symmetric 30% / 40% / 30% — the slow march toward totality,
    // the held darkness, the slow return.
    e.fadeIn      = 0.30f * d;
    e.peakHold    = 0.40f * d;
    e.fadeOut     = 0.30f * d;
    e.envelopeIn  = SkyEasing::Smoothstep;
    e.envelopeOut = SkyEasing::Smoothstep;
    // Peak: deep twilight with the corona implied by lifted stars and
    // a faint galactic band. Horizon stays a touch warm to read as
    // "ring of light around the moon" against the dark zenith.
    e.peak.horizonTint     = math::vec3(0.18f, 0.13f, 0.20f);
    e.peak.zenithTint      = math::vec3(0.02f, 0.02f, 0.06f);
    e.peak.groundTint      = math::vec3(0.04f, 0.04f, 0.05f);
    e.peak.worldRadiance   = 0.15f;
    e.peak.starDensity     = 0.30f;
    e.peak.starBrightness  = 0.85f;
    e.peak.galacticStrength = 0.18f;
    e.peak.galacticTint    = math::vec3(0.90f, 0.88f, 1.00f);
    e.name = "solar_eclipse";
    return e;
}

SkyEvent meteorShowerEvent(float startTime, float totalDuration) {
    const float d = totalDuration > 0.0f ? totalDuration : 0.0f;
    SkyEvent e;
    e.startTime = startTime;
    // Long held middle (70%), gentle ramps either side (15% each) —
    // the shower arrives, persists, fades.
    e.fadeIn      = 0.15f * d;
    e.peakHold    = 0.70f * d;
    e.fadeOut     = 0.15f * d;
    e.envelopeIn  = SkyEasing::Smoothstep;
    e.envelopeOut = SkyEasing::Smoothstep;
    // Peak: night sky with dense, fast-twinkling stars. The base
    // gradient is intentionally near-Atmosphere{}'s night defaults so
    // composing over `bloodMoonNight` / `auroraNight` does not
    // overwrite the night's signature — the perturbation is mostly
    // stellar.
    e.peak.horizonTint     = math::vec3(0.05f, 0.06f, 0.12f);
    e.peak.zenithTint      = math::vec3(0.01f, 0.02f, 0.05f);
    e.peak.groundTint      = math::vec3(0.02f, 0.02f, 0.03f);
    e.peak.worldRadiance   = 0.40f;
    e.peak.starDensity     = 0.90f;
    e.peak.starBrightness  = 1.40f;
    e.peak.starTwinkleRate = 2.50f;     // fast — many transient streaks
    e.peak.galacticStrength = 0.30f;
    e.name = "meteor_shower";
    return e;
}

SkyEvent sandstormEvent(float startTime, float totalDuration) {
    const float d = totalDuration > 0.0f ? totalDuration : 0.0f;
    SkyEvent e;
    e.startTime = startTime;
    // Long ramps (25% each) bracket a 50% held middle — the storm
    // builds, sits, recedes.
    e.fadeIn      = 0.25f * d;
    e.peakHold    = 0.50f * d;
    e.fadeOut     = 0.25f * d;
    e.envelopeIn  = SkyEasing::Smoothstep;
    e.envelopeOut = SkyEasing::Smoothstep;
    // Peak: ochre flatten. horizon/zenith/ground converge to a
    // dusty orange so the sky reads as "filled with suspended
    // particulate". worldRadiance drops because the sun is occluded
    // by the storm; celestial augments are wiped because they cannot
    // pierce the dust.
    e.peak.horizonTint     = math::vec3(0.78f, 0.55f, 0.32f);
    e.peak.zenithTint      = math::vec3(0.62f, 0.45f, 0.28f);
    e.peak.groundTint      = math::vec3(0.42f, 0.30f, 0.18f);
    e.peak.worldRadiance   = 0.60f;
    e.peak.starDensity     = 0.0f;
    e.peak.starBrightness  = 0.0f;
    e.peak.auroraStrength  = 0.0f;
    e.peak.galacticStrength = 0.0f;
    e.name = "sandstorm";
    return e;
}

}  // namespace mgfx::pbr
