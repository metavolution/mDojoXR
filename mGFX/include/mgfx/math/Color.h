#pragma once
//
// mgfx/math/Color.h — color space conversions
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — why "color in linear" matters for PBR
// ─────────────────────────────────────────────────────────────────────────────
//
// PBR math (Cook-Torrance, energy conservation, Fresnel, IBL convolutions)
// assumes that the values you're adding and multiplying are *linear light
// intensities*. Doubling a linear-space "0.4" really does mean "twice the
// photons hitting that pixel."
//
// Asset textures (albedo, atmosphere tints, UI swatches) are almost always
// authored in **sRGB**, a non-linear encoding designed so that 8-bit pixels
// look perceptually evenly spaced on a CRT — and, by happy accident, on
// every display since. sRGB allocates more bits to dark tones because human
// vision is more sensitive there.
//
// If you do BRDF math on sRGB values directly, your specular highlights
// blow out, your shadows crush, and every metal looks plastic. That's why
// the rule across every modern engine is:
//
//   sRGB textures      → decode to linear at sample time
//   BRDF / lighting    → all linear
//   final framebuffer  → encode back to sRGB at present time
//
// Vulkan handles most of this for free if you pick *_SRGB image formats —
// the GPU samples them through the sRGB→linear curve and writes them back
// through linear→sRGB. We still need the CPU-side conversion for:
//   * atmosphere/sky color literals authored in sRGB,
//   * lightingPreset.json parsing (artist-friendly hex/sRGB triples),
//   * unit tests that compare against pixel values from a swatch.
//
// We provide both the cheap gamma-2.2 approximation (good for ambient
// lighting authored values) and the exact IEC 61966-2-1 piecewise transform
// (correct for asset pipelines and conformance tests).
//
// ─────────────────────────────────────────────────────────────────────────────
//
// References:
//   IEC 61966-2-1:1999 (sRGB)              — the piecewise transform below
//   "Reading sRGB", Stephen Hill            — http://blog.selfshadow.com/
//   Real-Time Rendering 4e, §8.1.2          — gamma + sRGB pipelines
//
#include <cmath>

#include "Types.h"

namespace mgfx::math {

// ─── Cheap approximation: pow(x, 2.2) / pow(x, 1/2.2) ───────────────────────
//
// Use this when you're tinting a tone that's already perceptual-ish — sky
// colors, ambient swatches, anything not from an asset texture. It's about
// 40× cheaper than the exact transform on most ALUs.
inline float srgbToLinearFast(float c) {
    return std::pow(c, 2.2f);
}
inline float linearToSrgbFast(float c) {
    return std::pow(c, 1.0f / 2.2f);
}

// ─── Exact: IEC 61966-2-1 piecewise transform ───────────────────────────────
//
// Linearize sRGB. The piecewise split at 0.04045 keeps the toe linear so
// derivatives at zero stay finite — the pure-power curve has a vertical
// tangent at c=0 which makes Newton-style code (and texture filtering)
// misbehave near black.
inline float srgbToLinear(float c) {
    if (c <= 0.04045f) return c / 12.92f;
    return std::pow((c + 0.055f) / 1.055f, 2.4f);
}

// Encode linear → sRGB. The 0.0031308 split is the matching toe: below it,
// stretch by 12.92×; above, the 1/2.4 power curve dominates.
inline float linearToSrgb(float c) {
    if (c <= 0.0031308f) return 12.92f * c;
    return 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

// ─── Componentwise 3- and 4-channel transforms ──────────────────────────────
//
// Note: only RGB is gamma-encoded. Alpha is *always* linear, even in an
// "sRGB" texture. We preserve alpha through the wrappers below.
inline vec3 srgbToLinear(const vec3& c) {
    return {srgbToLinear(c.x), srgbToLinear(c.y), srgbToLinear(c.z)};
}
inline vec3 linearToSrgb(const vec3& c) {
    return {linearToSrgb(c.x), linearToSrgb(c.y), linearToSrgb(c.z)};
}
inline vec4 srgbToLinear(const vec4& c) {
    return {srgbToLinear(c.x), srgbToLinear(c.y), srgbToLinear(c.z), c.w};
}
inline vec4 linearToSrgb(const vec4& c) {
    return {linearToSrgb(c.x), linearToSrgb(c.y), linearToSrgb(c.z), c.w};
}

// ─── Luminance (Rec.709) ────────────────────────────────────────────────────
//
// Standard ITU-R BT.709 weights matched to human photopic sensitivity.
// Used by tonemap log-luminance auto-exposure and by tests that need a
// scalar "how bright is this pixel" without picking a channel.
constexpr float luminance(const vec3& linearRGB) {
    return 0.2126f * linearRGB.x + 0.7152f * linearRGB.y + 0.0722f * linearRGB.z;
}

// ─── Hex → linear ──────────────────────────────────────────────────────────
//
// Convenience for parsing artist-authored "#rrggbb" literals from JSON
// presets. Hex is always sRGB by convention.
inline vec3 fromHexSrgb(std::uint32_t rgb) {
    const float r = static_cast<float>((rgb >> 16) & 0xff) / 255.0f;
    const float g = static_cast<float>((rgb >>  8) & 0xff) / 255.0f;
    const float b = static_cast<float>((rgb >>  0) & 0xff) / 255.0f;
    return srgbToLinear(vec3{r, g, b});
}

}  // namespace mgfx::math
