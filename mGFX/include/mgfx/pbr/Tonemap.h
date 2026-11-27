#pragma once
//
// mgfx/pbr/Tonemap.h — HDR → display-referred tonemap curve library
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — why tonemapping isn't optional
// ─────────────────────────────────────────────────────────────────────────────
//
// PBR produces *physical* radiance values. A bright outdoor scene easily
// reaches 100+ in linear units; a sun disc, thousands. Your monitor maxes
// out at ~1.0 (or, for HDR displays, ~10.0). Tonemapping is the function
// that squashes the unbounded HDR signal into the bounded [0, 1] display
// range while preserving as much perceptual contrast as possible.
//
// "Squash" is the operative word — every curve trades off a different
// thing:
//
//   Linear         — clamps everything > 1 to white. Cheapest, ugliest.
//   Reinhard       — c / (1 + c). Smooth, slightly milky highlights.
//   Hejl           — Jim Hejl's curve. Rich, slightly contrasty.
//   Uncharted2     — John Hable's curve from U2. Strong toe (dark contrast)
//                    plus shoulder (highlight roll-off). Filmic feel.
//   ACES           — Academy Color Encoding System, the industry standard.
//                    The Narkowicz/Krzysztof "ACES Filmic" approximation
//                    we ship is very close to the full RRT+ODT for SDR.
//   AGX            — the production per-channel AgX sigmoid look.
//   PBRNeutral     — Khronos dark-offset compensation and hue-preserving shoulder.
//   AGXPunchy      — matrix-based AgX with the stronger contrast look.
//   AGX_Full       — the production AgX sigmoid with inset/outset color transforms.
//
// All curves take **linear sRGB** input (after exposure has already been
// applied) and return values approximately in [0, 1] suitable for writing
// to an sRGB framebuffer. The framebuffer's sRGB encoding handles the
// final gamma; the curves themselves only do *tone* mapping, not encoding.
//
// ─────────────────────────────────────────────────────────────────────────────
//
// References:
//   "Filmic Tonemapping" John Hable, 2010      — Uncharted2 curve
//   "ACES Tonemapper" Krzysztof Narkowicz, 2015 — the cheap fit we use
//   "AGX" Troy Sobotka, 2022                    — the saturation-safe one
//   "Tone Mapping" Hejl 2007                     — original Hejl curve
//
#include <cstdint>

#include "../math/Types.h"

namespace mgfx::pbr {

// ─────────────────────────────────────────────────────────────────────────────
// TonemapCurve enum is **the** ID we send to the shader as a push constant.
// Numeric values are stable across versions — they live in saved presets,
// JSON configs, and the GPU push-constant block. Don't reorder.
// ─────────────────────────────────────────────────────────────────────────────
enum class TonemapCurve : std::int32_t {
    Linear      = 0,
    Reinhard    = 1,
    Hejl        = 2,
    Uncharted2  = 3,
    ACES        = 4,
    AGX         = 5,
    PBRNeutral  = 6,
    AGXPunchy   = 7,
    AgXPunchy   = 7,
    AGX_Full    = 8,
};

inline constexpr std::int32_t kTonemapCurveCount = 9;

// Apply exposure (a linear pre-multiply) before the curve. Splitting it
// out keeps the curves themselves stateless — easy to test, easy to
// memcmp against shader output for parity.
inline math::vec3 applyExposure(const math::vec3& linear, float exposure) {
    return linear * exposure;
}

// ─── Individual curves (host-side reference) ────────────────────────────────

math::vec3 toneMapLinear(const math::vec3& c);
math::vec3 toneMapReinhard(const math::vec3& c);
math::vec3 toneMapHejl(const math::vec3& c);
math::vec3 toneMapUncharted2(const math::vec3& c);
math::vec3 toneMapACES(const math::vec3& c);
math::vec3 toneMapAGX(const math::vec3& c);
math::vec3 toneMapPBRNeutral(const math::vec3& c);
math::vec3 toneMapAGXPunchy(const math::vec3& c);
math::vec3 toneMapAGXFull(const math::vec3& c);

// Dispatch: pick a curve by enum. Useful for tests and CPU-side previews.
math::vec3 toneMap(const math::vec3& c, TonemapCurve curve);

}  // namespace mgfx::pbr
