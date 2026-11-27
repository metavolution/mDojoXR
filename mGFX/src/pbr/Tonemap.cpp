// Tonemap.cpp — host-side reference for the tonemap curve library
//
// Each curve is a near-translation of a publicly-documented filmic
// tonemapper. The GPU equivalent in shaders/lib/tonemap.glsl must match
// this code per channel; the parity test in tests/test_pbr_invariants.cpp
// flags any drift.

#include "mgfx/pbr/Tonemap.h"

#include <algorithm>
#include <cmath>

namespace mgfx::pbr {

namespace {

inline math::vec3 clamp01(const math::vec3& c) {
    return math::vec3(math::saturate(c.x), math::saturate(c.y), math::saturate(c.z));
}

}  // namespace

// ─── Linear: straight clamp. Reference for tests. ───────────────────────────
math::vec3 toneMapLinear(const math::vec3& c) {
    return clamp01(c);
}

// ─── Reinhard (1979): c / (1 + c). Smoothest, slightly milky. ──────────────
math::vec3 toneMapReinhard(const math::vec3& c) {
    return math::vec3(c.x / (1.0f + c.x),
                      c.y / (1.0f + c.y),
                      c.z / (1.0f + c.z));
}

// ─── Hejl 2007: (c · (6.2c + 0.5)) / (c · (6.2c + 1.7) + 0.06)
// The fit contains an encoded response; convert it back to linear before the
// common framebuffer encoding, matching the production fragment shader.
math::vec3 toneMapHejl(const math::vec3& c) {
    const math::vec3 x = math::vec3(std::max(0.0f, c.x - 0.004f),
                                     std::max(0.0f, c.y - 0.004f),
                                     std::max(0.0f, c.z - 0.004f));
    const math::vec3 num = x * (6.2f * x + math::vec3(0.5f));
    const math::vec3 den = x * (6.2f * x + math::vec3(1.7f)) + math::vec3(0.06f);
    return math::vec3(std::pow(num.x / den.x, 2.2f),
                      std::pow(num.y / den.y, 2.2f),
                      std::pow(num.z / den.z, 2.2f));
}

// ─── Uncharted 2 (Hable 2010): full filmic curve with separate toe/shoulder.
// Constants A..F are the "U2" presets Hable shipped publicly. W is the
// white point we normalise against.
math::vec3 toneMapUncharted2(const math::vec3& c) {
    constexpr float A = 0.15f, B = 0.50f, C = 0.10f, D = 0.20f, E = 0.02f, F = 0.30f;
    constexpr float W = 11.2f;
    auto curve = [&](math::vec3 x) {
        return math::vec3(((x.x * (A * x.x + C * B) + D * E) / (x.x * (A * x.x + B) + D * F)) - E / F,
                          ((x.y * (A * x.y + C * B) + D * E) / (x.y * (A * x.y + B) + D * F)) - E / F,
                          ((x.z * (A * x.z + C * B) + D * E) / (x.z * (A * x.z + B) + D * F)) - E / F);
    };
    const math::vec3 mapped = curve(2.0f * c);
    const math::vec3 whiteScale =
        math::vec3(1.0f) /
        math::vec3(((W * (A * W + C * B) + D * E) / (W * (A * W + B) + D * F)) - E / F);
    return mapped * whiteScale;
}

// ─── ACES Filmic (Narkowicz 2015 fit): ((c·(2.51c+0.03)) / (c·(2.43c+0.59)+0.14)).
// Industry default; close to the full RRT+ODT for SDR.
math::vec3 toneMapACES(const math::vec3& c) {
    constexpr float a = 2.51f, b = 0.03f, k = 2.43f, l = 0.59f, m = 0.14f;
    const math::vec3 num = c * (a * c + math::vec3(b));
    const math::vec3 den = c * (k * c + math::vec3(l)) + math::vec3(m);
    return clamp01(math::vec3(num.x / den.x, num.y / den.y, num.z / den.z));
}

// ─── AgX: RGB transforms + log contrast + optional look + linear output. ───
// Mirrors shaders/lib/tonemap.glsl. Matrices use GLM/GLSL column order.
// Reference: Blender AgX via Filament / three.js (links in the shader).
namespace {
math::vec3 agxContrastSignal(math::vec3 c) {
    const math::mat3 rec709To2020 = math::mat3(
        math::vec3(0.6274f, 0.0691f, 0.0164f),
        math::vec3(0.3293f, 0.9195f, 0.0880f),
        math::vec3(0.0433f, 0.0113f, 0.8956f));
    const math::mat3 inset = math::mat3(
        math::vec3(0.8566271533f, 0.1373189729f, 0.1118982130f),
        math::vec3(0.0951212405f, 0.7612419906f, 0.0767994186f),
        math::vec3(0.0482516061f, 0.1014390365f, 0.8113023684f));
    const float minLog = -12.47393f;
    const float maxLog = 4.026069f;
    math::vec3 encoded = inset * (rec709To2020 * glm::max(c, math::vec3(0.0f)));
    math::vec3 lg = glm::clamp((glm::log2(glm::max(encoded, math::vec3(1.0e-10f))) - minLog)
                    / (maxLog - minLog), math::vec3(0.0f), math::vec3(1.0f));
    math::vec3 v2 = lg * lg;
    math::vec3 v4 = v2 * v2;
    return clamp01(15.5f * v4 * v2 - 40.14f * v4 * lg + 31.96f * v4
                   - 6.868f * v2 * lg + 0.4298f * v2 + 0.1191f * lg - 0.00232f);
}

math::vec3 agxLinearOutput(math::vec3 signal) {
    const math::mat3 outset = math::mat3(
        math::vec3(1.1271005818f, -0.1413297635f, -0.1413297635f),
        math::vec3(-0.1106066431f, 1.1578237022f, -0.1106066431f),
        math::vec3(-0.0164939387f, -0.0164939387f, 1.2519364066f));
    const math::mat3 rec2020To709 = math::mat3(
        math::vec3(1.6605f, -0.1246f, -0.0182f),
        math::vec3(-0.5876f, 1.1329f, -0.1006f),
        math::vec3(-0.0728f, -0.0083f, 1.1187f));
    math::vec3 linear2020 = glm::pow(glm::max(outset * signal, math::vec3(0.0f)), math::vec3(2.2f));
    return clamp01(rec2020To709 * linear2020);
}

math::vec3 agxSigmoid1D(const math::vec3& c) {
    constexpr float minLog = -12.47393f;
    constexpr float maxLog =   4.026069f;
    constexpr float invSpan = 1.0f / (maxLog - minLog);
    auto encode = [&](float x) {
        const float lg = std::log2(std::max(x, 1.0e-12f));
        const float clamped = std::min(maxLog, std::max(minLog, lg));
        return (clamped - minLog) * invSpan;
    };
    math::vec3 lg = math::vec3(encode(c.x), encode(c.y), encode(c.z));
    auto sigmoid = [&](float v) {
        const float v2 = v * v;
        const float v4 = v2 * v2;
        return 15.5f * v4 * v2 - 40.14f * v4 * v + 31.96f * v4 - 6.868f * v2 * v +
               0.4298f * v2 + 0.1191f * v - 0.00232f;
    };
    return clamp01(math::vec3(sigmoid(lg.x), sigmoid(lg.y), sigmoid(lg.z)));
}

} // namespace

math::vec3 toneMapAGX(const math::vec3& c) {
    // ID 5 is the original production shader's per-channel sigmoid. Keep
    // that rendering stable; the matrix-based looks have separate IDs.
    return agxSigmoid1D(c);
}

// ─── Khronos PBR Neutral: dark-offset correction + hue-preserving shoulder. ───
math::vec3 toneMapPBRNeutral(const math::vec3& input) {
    const math::vec3 c = glm::max(input, math::vec3(0.0f));
    constexpr float startCompression = 0.8f - 0.04f;
    constexpr float desaturation = 0.15f;

    const float x = std::min(c.x, std::min(c.y, c.z));
    const float offset = x < 0.08f ? x - 6.25f * x * x : 0.04f;
    math::vec3 color = c - math::vec3(offset);

    const float peak = std::max(color.x, std::max(color.y, color.z));
    if (peak < startCompression) return clamp01(color);

    const float d = 1.0f - startCompression;
    const float newPeak = 1.0f - d * d / (peak + d - startCompression);
    color *= newPeak / peak;

    const float g = 1.0f - 1.0f / (desaturation * (peak - newPeak) + 1.0f);
    return clamp01(color + (math::vec3(newPeak) - color) * g);
}

// ─── Existing Punchy recipe, evaluated before AgX outset/linearization. ───
math::vec3 toneMapAGXPunchy(const math::vec3& c) {
    const math::vec3 base = agxContrastSignal(c);
    const math::vec3 contrasted(
        std::pow(std::max(base.x, 0.0f), 1.35f),
        std::pow(std::max(base.y, 0.0f), 1.35f),
        std::pow(std::max(base.z, 0.0f), 1.35f));
    const float luma = 0.2126f * contrasted.x + 0.7152f * contrasted.y + 0.0722f * contrasted.z;
    return agxLinearOutput(math::vec3(luma) + (contrasted - math::vec3(luma)) * 1.3f);
}

// ─── AGX Full (Sobotka 2022, 3x3 Rec.709 Inset -> Log2 Sigmoid -> 3x3 Outset):
// Preserves hue and prevents chroma clipping on intense saturated emitters by
// rotating Rec.709 primaries inward before applying the per-channel log-sigmoid,
// then applying the inverse outset transform and returning linear sRGB.
math::vec3 toneMapAGXFull(const math::vec3& c) {
    const math::vec3 pos = math::vec3(std::max(0.0f, c.x), std::max(0.0f, c.y), std::max(0.0f, c.z));
    // Column-major 3x3 AgX inset matrix (Sobotka / Blender 4.0 Rec.709):
    const math::vec3 inset(
        0.842479062253094f  * pos.x + 0.0784335999999992f * pos.y + 0.0792237451477643f * pos.z,
        0.0423282422610123f * pos.x + 0.878468636469772f  * pos.y + 0.0791661274605434f * pos.z,
        0.0423756549057051f * pos.x + 0.0784336f          * pos.y + 0.879142973793104f  * pos.z);

    const math::vec3 sig = agxSigmoid1D(inset);

    // Column-major 3x3 AgX outset matrix:
    const math::vec3 outset(
         1.19687900512017f   * sig.x - 0.0980208811401368f * sig.y - 0.0990297440797205f * sig.z,
        -0.0528968517574562f * sig.x + 1.15190312990417f   * sig.y - 0.0989611768448433f * sig.z,
        -0.0529716355144438f * sig.x - 0.0980434501171241f * sig.y + 1.15107367264116f   * sig.z);

    const math::vec3 clamped = clamp01(outset);
    return math::vec3(std::pow(clamped.x, 2.2f),
                      std::pow(clamped.y, 2.2f),
                      std::pow(clamped.z, 2.2f));
}

// ─── Dispatch by enum ID ────────────────────────────────────────────────────
math::vec3 toneMap(const math::vec3& c, TonemapCurve curve) {
    switch (curve) {
        case TonemapCurve::Linear:     return toneMapLinear(c);
        case TonemapCurve::Reinhard:   return toneMapReinhard(c);
        case TonemapCurve::Hejl:       return toneMapHejl(c);
        case TonemapCurve::Uncharted2: return toneMapUncharted2(c);
        case TonemapCurve::ACES:       return toneMapACES(c);
        case TonemapCurve::AGX:        return toneMapAGX(c);
        case TonemapCurve::PBRNeutral: return toneMapPBRNeutral(c);
        case TonemapCurve::AGXPunchy:  return toneMapAGXPunchy(c);
        case TonemapCurve::AGX_Full:   return toneMapAGXFull(c);
    }
    return toneMapACES(c);  // safe default
}

}  // namespace mgfx::pbr
