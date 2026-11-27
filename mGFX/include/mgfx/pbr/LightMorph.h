#pragma once
//
// mgfx/pbr/LightMorph.h — time-driven LightDescriptor morph driver
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — lights as the missing third member of the morph family
// ─────────────────────────────────────────────────────────────────────────────
//
// The pbr layer offers two temporal morph drivers already:
//
//   MaterialMorph  — smoothly transitions between two `Material` surfaces
//   SkyDriver      — advances a SkySchedule + event queue through time
//
// `LightMorph` closes the symmetry: it smoothly transitions a single
// `LightDescriptor` from one authored state to another.
//
// The canonical use case is a dawn-to-day sun transition:
//
//     LightMorph sunrise {
//         .from = pbr::rig::moonlitNight().slots[0],   // faint cool moon
//         .to   = pbr::rig::daytimeSun().slots[0],     // bright warm sun
//         .durationSeconds = 30.0f,
//         .curve = EaseCurve::SmoothStep,
//         .mode  = MorphMode::Once,
//     };
//     // per-frame:
//     auto reg = engine.currentLights();
//     reg.slots[0] = sunrise.tick(dt);
//     engine.setLights(reg);
//
// Other scenarios:
//   * EaseCurve::Pulse + MorphMode::Loop   → candle flicker (radiance pulse)
//   * MorphMode::PingPong                  → slow mood breathing (fill colour)
//   * MorphMode::Once                      → fade-in of a spotlight on cue
//   * chained morphs (finished() guard)    → multi-beat theatrical sequence
//
// ─────────────────────────────────────────────────────────────────────────────
// DESIGN — reuse without duplication (P11)
// ─────────────────────────────────────────────────────────────────────────────
//
// `MaterialMorph.h` already defines the shared vocabulary:
//   EaseCurve  — curve shapes (Linear, SmoothStep, EaseIn/Out/InOut, Pulse)
//   MorphMode  — temporal modes (Once, Loop, PingPong)
//   wave::     — sawtoothFrac + triangle (the saw/triangle primitives)
//   detail::   — phaseFromElapsed, applyEase, nonNegative
//
// The comment in MaterialMorph.h says explicitly that these are reusable
// "without dragging in MaterialMorph". We include it here to share the same
// vocabulary rather than duplicating the enum bodies. Including MaterialMorph
// from LightMorph is a deliberate horizontal dependency within the pbr layer
// (P2 allows same-layer coupling when the coupling is intentional and mutual).
//
// ─────────────────────────────────────────────────────────────────────────────
// BLEND SEMANTICS — what each field does during interpolation
// ─────────────────────────────────────────────────────────────────────────────
//
// Morphable (interpolated):
//   positionOrDirection  NLERP for Directional (it's a unit direction);
//                        linear lerp for Point/Spot/Area (it's a world pos).
//   color, radiance      linear lerp  (HDR-safe — no gamma correction needed
//                        here; the pack() call does that downstream)
//   spotDirection        NLERP (always a unit direction)
//   innerConeRadians, outerConeRadians   linear lerp (radians are linear)
//   rangeMeters, falloffExponent         linear lerp
//   rightVector, upVector, width, height NLERP + lerp (area light frame)
//
// Non-morphable (copied verbatim from `from`):
//   kind         — the shader dispatches on kind; a fractional kind is
//                  uninterpretable. If `from.kind != to.kind`, `blendLight`
//                  returns `from` for all t.
//   isStatic     — bookkeeping flag; changing it mid-morph has no GPU effect
//   castsShadow  — atlas tile is assigned at setLights(); changing it mid-
//                  morph could invalidate a running shadow tile assignment
//   label        — debug string; not GPU-relevant
//
// NLERP vs SLERP:
//   For light directions, the angle range is typically < 90° (e.g., sun arc
//   during golden hour). NLERP error is O(sin²(θ/2)) ≈ negligible below 45°.
//   SLERP requires quaternion wrapping or Rodrigues, costs transcendentals,
//   and is materially better only above 90°. The pbr layer avoids per-frame
//   transcendentals in hot morph code — NLERP is the correct choice here.
//
// ─────────────────────────────────────────────────────────────────────────────
// CONTRACT
// ─────────────────────────────────────────────────────────────────────────────
//
//   1. Endpoint identity
//        sample() at elapsed = 0    → blendLight(from, to, f(0)) = from
//        sample() at elapsed = dur  → blendLight(from, to, f(1)) = to
//        (Except Pulse curve, which returns `from` at both endpoints.)
//
//   2. Kind-mismatch guard
//        If from.kind != to.kind, blendLight returns `from` for every t.
//
//   3. Degenerate NLERP guard
//        If the lerped direction collapses to near-zero (antipodal inputs),
//        blendLight returns the `from` direction rather than producing NaN.
//
//   4. Mode invariants — inherited from MaterialMorph:
//        Once: clamps at 1 after duration; finished() → true.
//        Loop / PingPong: infinite; finished() → always false.
//
//   5. Negative dt clamped at zero — rewind via reset().
//
//   6. Zero / negative duration → snap to `to`.
//
#include <glm/geometric.hpp>   // glm::dot, glm::normalize

#include "Light.h"
#include "MaterialMorph.h"   // EaseCurve, MorphMode, wave::, detail::

namespace mgfx::pbr {

// ─── blendLight ───────────────────────────────────────────────────────────
//
// Pure interpolation primitive for LightDescriptor. Returns a new descriptor
// whose morphable fields are lerped/NLERPed between `a` and `b` at factor `t`.
//
// t ≤ 0.0f → returns `a` exactly (endpoint identity).
// t ≥ 1.0f → returns `b` exactly (endpoint identity).
// a.kind != b.kind → returns `a` for all t (kind-mismatch sentinel).
//
// All intermediate values are well-defined floats — no NaN, no Inf —
// provided `a` and `b` are well-formed descriptors from the rig factories.
inline LightDescriptor blendLight(const LightDescriptor& a,
                                   const LightDescriptor& b,
                                   float t) {
    if (t <= 0.0f) return a;
    if (t >= 1.0f) return b;
    if (a.kind != b.kind) return a;

    // NLERP: lerp the two vectors, then normalize. If the lerp result is
    // near-zero (inputs are antipodal), fall back to the `from` vector to
    // avoid NaN from normalizing a degenerate length. This can only happen
    // when both inputs are non-zero and exactly opposite — extremely rare
    // in authored light rigs.
    const auto nlerp = [t](const math::vec3& va,
                            const math::vec3& vb) noexcept -> math::vec3 {
        const math::vec3 v   = va + t * (vb - va);
        const float      dot = glm::dot(v, v);
        return dot > 1e-8f ? glm::normalize(v) : va;
    };

    const auto lerp  = [t](float fa, float fb) noexcept -> float {
        return fa + t * (fb - fa);
    };

    LightDescriptor out = a;   // inherit kind, isStatic, castsShadow, label

    // ── positionOrDirection ────────────────────────────────────────────────
    // Directional: unit direction (NLERP to stay on the unit sphere).
    // Point / Spot / Area: world position (linear lerp — not a direction).
    if (a.kind == LightKind::Directional) {
        out.positionOrDirection = nlerp(a.positionOrDirection, b.positionOrDirection);
    } else {
        out.positionOrDirection = a.positionOrDirection
                                + t * (b.positionOrDirection - a.positionOrDirection);
    }

    // ── colour + intensity ────────────────────────────────────────────────
    out.color    = a.color + t * (b.color - a.color);
    out.radiance = lerp(a.radiance, b.radiance);

    // ── Spot: cone axis + half-angles ─────────────────────────────────────
    // spotDirection is a unit vector for all light kinds, but only consumed
    // by the Spot path in the shader. NLERP keeps it on the unit sphere.
    out.spotDirection    = nlerp(a.spotDirection, b.spotDirection);
    out.innerConeRadians = lerp(a.innerConeRadians, b.innerConeRadians);
    out.outerConeRadians = lerp(a.outerConeRadians, b.outerConeRadians);

    // ── Point / Spot: falloff ─────────────────────────────────────────────
    out.rangeMeters     = lerp(a.rangeMeters,     b.rangeMeters);
    out.falloffExponent = lerp(a.falloffExponent, b.falloffExponent);

    // ── Area: orthonormal frame + dimensions ──────────────────────────────
    out.rightVector = nlerp(a.rightVector, b.rightVector);
    out.upVector    = nlerp(a.upVector,    b.upVector);
    out.width       = lerp(a.width,  b.width);
    out.height      = lerp(a.height, b.height);

    return out;
}

// ─── LightMorph ───────────────────────────────────────────────────────────
//
// Time-driven morph driver for a single LightDescriptor. Mirrors the
// structure of `MaterialMorph` exactly: A/B endpoints, a duration clock,
// an easing curve, and a loop mode.
//
// Pure value type — no heap, no virtuals. Embed anywhere: stack, scene node
// payload, vector<LightMorph> for a VFX conductor, etc.
//
// Per-frame idiom:
//
//     LightDescriptor live = morph.tick(dt);   // advance + sample
//     auto reg = snapshot;
//     reg.slots[slotIndex] = live;
//     engine.setLights(reg);
//
struct LightMorph {
    LightDescriptor from{};
    LightDescriptor to{};
    float     durationSeconds = 1.0f;
    float     elapsedSeconds  = 0.0f;
    EaseCurve curve = EaseCurve::SmoothStep;
    MorphMode mode  = MorphMode::Once;

    // ── Sample without advancing ─────────────────────────────────────────
    // Pure: same elapsedSeconds → same result. Useful for preview UIs and
    // test pinning without mutating elapsedSeconds.
    LightDescriptor sample() const {
        // Duration sentinel: ≤0 means "instant snap". blendLight(a,b,1)
        // correctly applies kind-mismatch guard and endpoint identity.
        if (durationSeconds <= 0.0f) {
            return blendLight(from, to, 1.0f);
        }
        const float u     = detail::phaseFromElapsed(
                                detail::nonNegative(elapsedSeconds),
                                durationSeconds, mode);
        const float eased = detail::applyEase(curve, u);
        return blendLight(from, to, eased);
    }

    // ── Advance and sample ────────────────────────────────────────────────
    // Advances elapsed by max(0, dt) and returns the new descriptor.
    // Idiomatic per-frame call: `light = morph.tick(frame.dt)`.
    LightDescriptor tick(float dt) {
        const float previous = elapsedSeconds;
        elapsedSeconds += detail::nonNegative(dt);
        try {
            return sample();
        } catch (...) {
            elapsedSeconds = previous;
            throw;
        }
    }

    // Reset to the beginning. Does not change from/to/duration/curve/mode.
    void reset() noexcept { elapsedSeconds = 0.0f; }

    // True only for Once mode after the full duration has elapsed.
    // Loop / PingPong are infinite and never return true.
    bool finished() const noexcept {
        return mode == MorphMode::Once
            && (durationSeconds <= 0.0f || elapsedSeconds >= durationSeconds);
    }

    // Raw (un-eased) phase ∈ [0,1] under the configured mode. Exposed so
    // callers can reason about position in the arc without re-deriving the
    // wrap math — e.g., to drive a parallel animation off the same clock.
    float progress() const noexcept {
        if (durationSeconds <= 0.0f) return 1.0f;
        return detail::phaseFromElapsed(detail::nonNegative(elapsedSeconds),
                                        durationSeconds, mode);
    }
};

}  // namespace mgfx::pbr
