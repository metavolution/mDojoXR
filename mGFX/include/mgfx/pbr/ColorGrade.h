#pragma once
//
// mgfx/pbr/ColorGrade.h — a display-grade snapshot (ASC CDL + exposure + tonemap)
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — the grading snapshot in the schedule family
// ─────────────────────────────────────────────────────────────────────────────
//
// The pbr/ "snapshot" types are plain CPU structs that pack into an immutable
// value a schedule can interpolate (P3 one-way flow):
//
//   Atmosphere    — the sky/mood snapshot        (SkySchedule)
//   Material      — the surface snapshot          (MaterialTimeline)
//   CameraPose    — the view snapshot             (CameraSchedule)
//   ColorGrade    — the *look* snapshot           (ColorGradeSchedule, this file)
//
// ColorGrade is the missing cinematic axis: alongside where the camera is, what
// the sky looks like, and how the lights are rigged, it captures how the final
// image is graded. Its fields map 1:1 onto the ASC-CDL block the post pipeline
// already consumes (`PostProcessConfig::colorGrading*` + `exposure` +
// `tonemapCurve`), so a scheduled grade is directly wireable — the app layer
// copies the sampled ColorGrade into PostProcessConfig each frame. pbr/ never
// depends upward on that struct; it only produces the value (P2 layering).
//
// ─────────────────────────────────────────────────────────────────────────────
// ASC CDL — the industry-standard primary grade
// ─────────────────────────────────────────────────────────────────────────────
//
// The American Society of Cinematographers' Color Decision List is three
// per-channel operators applied in order, then a saturation control:
//
//   graded = pow( max(in · slope + offset, 0), power )     // slope=gain,
//                                                          // offset=lift,
//                                                          // power=gamma
//   out    = mix( luma(graded), graded, saturation )
//
// mGFX adds a `strength` that blends the whole grade back toward the ungraded
// input, so a grade dials in continuously (and a scheduled grade fades on/off).
// `applyCDL` below is the host reference for that math; it stays bit-identical
// to the shader's grading path for parity testing.
//
// ─────────────────────────────────────────────────────────────────────────────
// SENTINEL DISCIPLINE (P1)
// ─────────────────────────────────────────────────────────────────────────────
//
// A default-constructed ColorGrade is the *identity look*: slope 1, offset 0,
// power 1, saturation 1, strength 1, exposure 1, ACES. `applyCDL(c, {}) == c`
// to floating-point tolerance — the neutral grade contributes nothing without
// any branch, exactly like every other identity snapshot in the engine.
//
// Pure pbr/ layer (P2). Depends on math/Types.h + Tonemap.h + STL only.
//
#include "../math/Types.h"
#include "Tonemap.h"

namespace mgfx::pbr {

// ─── The grade snapshot ─────────────────────────────────────────────────────
//
// Field → PostProcessConfig mapping (the app layer copies these across):
//   exposure   → exposure                 (linear pre-tonemap multiply)
//   tonemap    → tonemapCurve
//   slope      → colorGradingSlope.rgb    (ASC CDL gain)
//   offset     → colorGradingOffset.rgb   (ASC CDL lift)
//   power      → colorGradingPower.rgb    (ASC CDL gamma)
//   saturation → colorGradingSaturation
//   strength   → colorGradingStrength
//
struct ColorGrade {
    float        exposure   = 1.0f;                  // linear pre-tonemap multiply
    TonemapCurve tonemap    = TonemapCurve::ACES;    // display transform
    math::vec3   slope      = math::vec3(1.0f);      // ASC CDL slope  (gain)
    math::vec3   offset     = math::vec3(0.0f);      // ASC CDL offset (lift)
    math::vec3   power      = math::vec3(1.0f);      // ASC CDL power  (gamma)
    float        saturation = 1.0f;                  // 0 = greyscale, 1 = neutral
    float        strength   = 1.0f;                  // grade mix back toward input
};

// ─── Host reference for the CDL grade ───────────────────────────────────────
//
// Exposure is intentionally NOT folded in here — it is the pre-tonemap multiply
// owned by Tonemap.h's applyExposure(); this function is exactly the shader's
// `colorGrading` block so the two can be memcmp-compared.
//
//   graded = pow(max(linear·slope + offset, 0), power)
//   sat    = mix(luma(graded), graded, saturation)   // Rec.709 luma
//   return   mix(linear, sat, strength)
//
math::vec3 applyCDL(const math::vec3& linear, const ColorGrade& g) noexcept;

// Field-wise blend. Continuous fields lerp; the tonemap enum is a nearest pick
// (a<0.5 → a, else b) because curve IDs do not interpolate. Saturates u to
// [0, 1]. blendColorGrades(identity, identity, u) == identity for all u.
ColorGrade blendColorGrades(const ColorGrade& a, const ColorGrade& b, float u) noexcept;

// ─── Named single-grade builders (compose into schedules or use standalone) ──

// The identity/neutral look — explicit alias for ColorGrade{} at call sites.
inline ColorGrade neutralGrade() noexcept { return ColorGrade{}; }

// Warm the image: push red, pull blue, gentle shadow lift, a touch more
// saturation. Right for golden-hour beats and interiors.
inline ColorGrade warmGrade(float strength = 1.0f) noexcept {
    ColorGrade g;
    g.slope      = math::vec3(1.08f, 1.00f, 0.90f);
    g.offset     = math::vec3(0.02f, 0.01f, -0.01f);
    g.saturation = 1.05f;
    g.strength   = strength;
    return g;
}

// Cool the image: push blue, pull red, slight desaturation. Uses AGX because
// it holds saturated night lights without neon-white-out.
inline ColorGrade coolGrade(float strength = 1.0f) noexcept {
    ColorGrade g;
    g.slope      = math::vec3(0.90f, 0.98f, 1.10f);
    g.offset     = math::vec3(-0.01f, 0.00f, 0.02f);
    g.saturation = 0.92f;
    g.tonemap    = TonemapCurve::AGX;
    g.strength   = strength;
    return g;
}

// Bleach-bypass: raised contrast, crushed gamma, heavy desaturation — the
// classic silver-retention war-film look. Uncharted2's toe/shoulder suits it.
inline ColorGrade bleachBypassGrade(float strength = 1.0f) noexcept {
    ColorGrade g;
    g.slope      = math::vec3(1.15f);
    g.power      = math::vec3(0.90f);
    g.saturation = 0.55f;
    g.tonemap    = TonemapCurve::Uncharted2;
    g.strength   = strength;
    return g;
}

}  // namespace mgfx::pbr
