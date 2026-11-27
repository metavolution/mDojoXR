#pragma once
//
// mgfx/pbr/MaterialMorph.h — time-driven Material morph driver
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — what this layer adds on top of MaterialMix
// ─────────────────────────────────────────────────────────────────────────────
//
// `pbr::mix(a, b, t, mask)` is the *spatial* primitive: given two endpoint
// surfaces and a phase t ∈ [0,1], return the interpolated Material. It is
// pure, total, and sentinel-preserving — but it does not know about time.
//
// Real effects evolve in time: rain accumulating over six seconds, an
// ember pulse on a one-second loop, an iridescence surge that ping-pongs
// while a power-up is held. `MaterialMorph` is the *temporal* primitive
// that drives `mix()` from a clock:
//
//     MaterialMorph m{
//         .from     = preset::mattePaint(),
//         .to       = preset::wetVarnish(),
//         .duration = 6.0f,
//         .curve    = EaseCurve::SmoothStep,
//         .mask     = MixMask::Surface | MixMask::Coats,
//         .mode     = MorphMode::Once,
//     };
//     // Per-frame:
//     scene.materials[id] = m.tick(dt);
//
// The driver is a pure value type — no allocations, no virtuals, no
// heap state. Construct one per running effect, tick per frame, drop
// when finished. Works equally well as a stack local, a struct field,
// or a vector entry inside a future conductor that fans out hundreds.
//
// ─────────────────────────────────────────────────────────────────────────────
// CONTRACT (test-pinnable invariants)
// ─────────────────────────────────────────────────────────────────────────────
//
//   1. Endpoint identity
//      sample() at elapsedSeconds = 0    → byte-equal to mix(from, to, 0)
//      sample() at elapsedSeconds = dur  → byte-equal to mix(from, to, 1)
//      Holds for every (curve, mask, mode) combination.
//
//   2. Sentinel preservation (forwarded from MaterialMix)
//      If `from` and `to` both leave a feature at sentinel, every sample
//      is also at sentinel. The shader's bypass branches stay hot.
//
//   3. Mask isolation (forwarded from MaterialMix)
//      Fields outside the mask are taken verbatim from `from` for every
//      sample. Surface-only morph never touches Emission.
//
//   4. Mode invariants
//      Once     : after t ≥ dur, sample() == mix(from, to, 1) and
//                 finished() returns true.
//      Loop     : phase wraps as a saw-tooth — at t = N · dur (any
//                 integer N ≥ 0), sample() == mix(from, to, 0) = from.
//                 finished() never returns true.
//      PingPong : phase reflects at the cycle boundary — sample() at
//                 t = α·dur and t = (2−α)·dur produce the same Material
//                 for any α ∈ [0,1]. finished() never returns true.
//
//   5. Curve monotonicity (Once + Linear/SmoothStep/EaseIn/EaseOut/EaseInOut)
//      Continuous fields lerp monotonically across a tick sweep.
//      Pulse intentionally violates this — peaks at midpoint, returns
//      to `from`. Tests pin Pulse separately.
//
//   6. Negative dt is clamped at zero
//      tick() never rewinds time; rewinding is reset()'s job. This keeps
//      the driver total and keeps Loop/PingPong phase math single-branch.
//
//   7. Zero / negative duration snaps to `to`
//      A duration ≤ 0 is treated as a one-frame instant transition:
//      sample() returns mix(from, to, 1) for any elapsed.
//
// All seven hold by construction (no domain assertions needed).
//

#include <cstdint>

#include "Material.h"
#include "MaterialMix.h"

namespace mgfx::pbr {

// ─── EaseCurve ────────────────────────────────────────────────────────────
//
// Phase-shaping function f : [0,1] → ℝ applied before the spatial mix().
// All curves except Pulse satisfy f(0)=0, f(1)=1; Pulse satisfies
// f(0)=f(1)=0 and peaks at f(½)=1 (a "there-and-back" arc).
//
// The shape determines the *velocity profile* of the morph — how fast
// the surface evolves through the transition. Pure mathematics; no
// state, no allocation, no branching at the call site (constexpr).
//
//   Linear       f(t) = t                      identity, constant velocity
//   SmoothStep   f(t) = 3t² − 2t³ = t²(3 − 2t) Hermite smoothstep, C¹ ends
//   EaseIn       f(t) = t²                     power-law accelerator
//   EaseOut      f(t) = 1 − (1 − t)²           power-law decelerator
//   EaseInOut    f(t) = 6t⁵ − 15t⁴ + 10t³      Perlin smootherstep, C² ends
//   Pulse        f(t) = 4t(1 − t)              parabolic pulse, peaks at ½
//
// References:
//   Hermite smoothstep — used in GLSL `smoothstep(edge0, edge1, x)`.
//     Has zero first derivative at endpoints (no velocity discontinuity).
//   Smootherstep — Perlin, "Improving Noise" (SIGGRAPH 2002). Has zero
//     first AND second derivatives at endpoints (no jerk discontinuity);
//     the same polynomial Perlin used to fade noise gradients.
//   Penner easing — Robert Penner's 2003 easing equations catalogue. The
//     EaseIn/EaseOut here are the quadratic family (in/out quad).
//   Pulse — chosen over sin(π·t) because sin(π) ≈ 8.7×10⁻⁸ in float
//     breaks endpoint-identity tests, and the parabola is constexpr-pure
//     with no transcendentals.
enum class EaseCurve : std::uint8_t {
    Linear,
    SmoothStep,
    EaseIn,
    EaseOut,
    EaseInOut,
    Pulse,
};

// ─── MorphMode ────────────────────────────────────────────────────────────
//
// How `elapsed / duration` maps to a phase ∈ [0,1]. Three classical
// signal-processing waveforms applied to time:
//
//   Once      one-shot, clamps at 1 after duration (transitions, fades)
//   Loop      saw-tooth: 0→1, snap to 0, 0→1, …  (heartbeat, blink)
//   PingPong  triangle:  0→1→0→1→0, …            (charge-up / cool-down)
enum class MorphMode : std::uint8_t {
    Once,
    Loop,
    PingPong,
};

// ─── wave:: — reusable temporal-phase primitives ──────────────────────────
//
// These are the math kernels behind Loop / PingPong. They live in their
// own mini-namespace because they are fully general — any future driver
// (light pulse, sky tint cycle, atmosphere fade) can call them without
// dragging in MaterialMorph. Pure functions of one float; no state.
//
// CONTRACT
//   sawtoothFrac(t) ∈ [0, 1)        for t ≥ 0
//   triangle(t)     ∈ [0, 1]        for t ≥ 0
//   Both are 1-periodic / 2-periodic respectively, with exact wrap at
//   integer / even-integer boundaries (the boundary lands on phase 0).
namespace wave {

// Saw-tooth fractional part: frac(t) = t − ⌊t⌋. Period = 1.
//
// MATH. For t ≥ 0 the truncating cast `(int)t` equals ⌊t⌋, so the
// expression `t − (float)(int)t` computes the fractional part directly
// without pulling in <cmath>. Caller guarantees t ≥ 0 (the morph driver
// clamps elapsed seconds with `nonNegative`); the `< 0` arm below is
// defensive against tiny floating-point rounding excursions only.
//
// RANGE. Truncation cast is well-defined for all `int`-representable
// values, i.e. up to ~2.1×10⁹. With duration ≥ 1 ms, that supports
// ~24 days of continuous looping before the cast saturates — well past
// any realistic morph lifetime in a real-time app.
constexpr float sawtoothFrac(float t) noexcept {
    const float f = t - static_cast<float>(static_cast<int>(t));
    return f < 0.0f ? f + 1.0f : f;
}

// Triangle wave: rises 0→1 over [0,1], falls 1→0 over [1,2], repeat.
//
// IDENTITY. Closed-form: |2·sawtoothFrac(t/2) − 1| reflected. We use
// the equivalent two-step form (split sawtooth and absolute-value
// shape) because it stays branch-free in spirit and reads naturally:
//   1. f = sawtoothFrac(t/2)·2  ∈ [0, 2)   — phase within one period
//   2. if f ≤ 1: rising ramp;  else: 2 − f gives the falling ramp
constexpr float triangle(float t) noexcept {
    const float f = sawtoothFrac(t * 0.5f) * 2.0f;
    return f <= 1.0f ? f : (2.0f - f);
}

}  // namespace wave

namespace detail {

// Apply the easing curve to a clamped phase u ∈ [0,1]. Constexpr so the
// compiler can fold the dispatch when `curve` is a compile-time constant.
//
// All non-Pulse curves preserve endpoints (f(0)=0, f(1)=1) so the
// MaterialMorph endpoint-identity contract is automatic for them.
// Pulse intentionally does not, and Pulse-Once therefore returns to
// `from` at duration — see the curve doc above for why this is useful.
constexpr float applyEase(EaseCurve curve, float u) noexcept {
    switch (curve) {
        case EaseCurve::Linear:     return u;
        case EaseCurve::SmoothStep: return u * u * (3.0f - 2.0f * u);
        case EaseCurve::EaseIn:     return u * u;
        case EaseCurve::EaseOut: {
            const float v = 1.0f - u;
            return 1.0f - v * v;
        }
        case EaseCurve::EaseInOut:
            // Horner-form smootherstep: u³·(u·(6u − 15) + 10).
            return u * u * u * (u * (u * 6.0f - 15.0f) + 10.0f);
        case EaseCurve::Pulse:
            return 4.0f * u * (1.0f - u);
    }
    return u;  // unreachable — defensive default keeps the function total
}

// Map raw elapsed seconds to a phase ∈ [0,1] under the given mode.
//
// `elapsed`  : non-negative seconds since reset (driver-clamped)
// `duration` : strictly positive (driver short-circuits on ≤0)
//
// Returns:
//   Once     : min(elapsed / dur, 1)                ∈ [0,1]
//   Loop     : sawtoothFrac(elapsed / dur)          ∈ [0,1)
//   PingPong : triangle(elapsed / dur)              ∈ [0,1]
//
// The Loop/PingPong cases are one-line forwards to wave:: — the math
// is identical, the helper names make the intent self-documenting.
constexpr float phaseFromElapsed(float elapsed, float duration,
                                  MorphMode mode) noexcept {
    const float raw = elapsed / duration;
    switch (mode) {
        case MorphMode::Once:     return raw >= 1.0f ? 1.0f : raw;
        case MorphMode::Loop:     return wave::sawtoothFrac(raw);
        case MorphMode::PingPong: return wave::triangle(raw);
    }
    return 0.0f;  // unreachable — defensive default
}

// Clamp negative values at zero. `tick(dt)` must never rewind: reset()
// is the supported rewind primitive, and Loop/PingPong already produce
// retrograde phase without needing negative time. Keeping `dt ≥ 0` also
// removes a sign-branch from the wrap math above.
constexpr float nonNegative(float v) noexcept {
    return v < 0.0f ? 0.0f : v;
}

}  // namespace detail

// ─── MaterialMorph ────────────────────────────────────────────────────────
// Pure value type — copy/move freely, store in vectors, embed in scene
// node payloads. No virtual methods, no heap, no PIMPL. The renderer
// consumes the result of tick() as an ordinary `Material`.
struct MaterialMorph {
    Material  from{};
    Material  to{};
    float     durationSeconds = 1.0f;
    float     elapsedSeconds  = 0.0f;
    EaseCurve curve = EaseCurve::SmoothStep;
    MixMask   mask  = MixMask::All;
    MorphMode mode  = MorphMode::Once;

    // ── Sample without advancing ─────────────────────────────────────
    // Pure: same inputs → same Material, byte-identical pack(). Useful
    // for rewind/preview UIs and for pinning the endpoint contracts in
    // tests without touching elapsedSeconds.
    Material sample() const noexcept {
        // Duration sentinel: ≤ 0 means "instant snap to to". Returning
        // mix(from, to, 1) keeps mask isolation intact (unmasked fields
        // still come from `from`) — a one-line sentinel, not a hidden
        // branch with subtle cases.
        if (durationSeconds <= 0.0f) {
            return mix(from, to, 1.0f, mask);
        }
        const float u    = detail::phaseFromElapsed(
                                detail::nonNegative(elapsedSeconds),
                                durationSeconds, mode);
        const float eased = detail::applyEase(curve, u);
        return mix(from, to, eased, mask);
    }

    // ── Advance and sample ───────────────────────────────────────────
    // Advances elapsedSeconds by max(0, dt) and returns the new sample.
    // Idiomatic per-frame call: `mat = morph.tick(frame.dt)`.
    Material tick(float dt) noexcept {
        elapsedSeconds += detail::nonNegative(dt);
        return sample();
    }

    // Rewind to the start without changing any other field.
    void reset() noexcept { elapsedSeconds = 0.0f; }

    // True only for Once mode after the morph has reached duration.
    // Loop / PingPong are infinite by design and never report finished.
    bool finished() const noexcept {
        return mode == MorphMode::Once
            && (durationSeconds <= 0.0f || elapsedSeconds >= durationSeconds);
    }

    // Raw (un-eased) phase ∈ [0,1] under the configured mode. Exposed
    // so callers / tests can reason about position without re-deriving
    // the saw-tooth or triangle wrap math.
    float progress() const noexcept {
        if (durationSeconds <= 0.0f) return 1.0f;
        return detail::phaseFromElapsed(detail::nonNegative(elapsedSeconds),
                                         durationSeconds, mode);
    }
};

}  // namespace mgfx::pbr
