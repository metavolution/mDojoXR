// shaders/lib/tonemap.glsl — HDR→display tonemap curves for the mGFX pipeline.
//
// Contains `saturate3` (clamp-to-[0,1] per channel) plus nine named curves
// and the `dispatchTonemap` switch that maps mgfx::pbr::TonemapCurve IDs to
// them. Curve IDs are stable across engine versions — do not reorder the
// switch arms.
//
// MIRROR — every curve here is the per-channel GPU translation of the host
// implementation in src/pbr/Tonemap.cpp. If a curve is retuned, retune both
// sides. The invariant test [4] in the host suite covers monotonicity; a
// GPU parity test arrives in a later phase.
//
// SCOPE — display-space, post-tonemap only. These functions map unbounded
// linear-HDR tristimulus values to [0,1] display-referred RGB. Do not apply
// them inside the PBR evaluation loop.
//
// USAGE
//   #include "lib/tonemap.glsl"
// The glslc -I flag in CMakeLists.txt covers this file automatically.

#ifndef MGFX_SHADERS_LIB_TONEMAP_GLSL
#define MGFX_SHADERS_LIB_TONEMAP_GLSL

// Clamp-to-01 per channel. Used by every curve that needs it and by the
// SSR/GTAO helpers in post.frag (hoisted here so all consumers share one def).
vec3 saturate3(vec3 c) { return clamp(c, vec3(0.0), vec3(1.0)); }

vec3 tonemapLinear(vec3 c)   { return saturate3(c); }
vec3 tonemapReinhard(vec3 c) { return c / (1.0 + c); }

// Hejl 2007 — bakes sRGB gamma into the curve. The sRGB framebuffer will
// encode again, so we un-do the bake (pow 2.2) before writing. Visual result
// equals the host curve while all curves share the same write path.
vec3 tonemapHejl(vec3 c) {
    vec3 x   = max(vec3(0.0), c - 0.004);
    vec3 num = x * (6.2 * x + vec3(0.5));
    vec3 den = x * (6.2 * x + vec3(1.7)) + vec3(0.06);
    vec3 encoded = num / den;
    return pow(encoded, vec3(2.2));
}

// Uncharted 2 (Hable 2010) — S-curve with configurable toe/shoulder.
// The white-point normalisation (÷ ws) keeps peak whites at 1.0.
vec3 tonemapU2(vec3 c) {
    const float A = 0.15, B = 0.50, C = 0.10, D = 0.20, E = 0.02, F = 0.30;
    const float W = 11.2;
    vec3 x = 2.0 * c;
    vec3 num = x * (A * x + vec3(C * B)) + vec3(D * E);
    vec3 den = x * (A * x + vec3(B))     + vec3(D * F);
    vec3 mapped = num / den - vec3(E / F);
    float wNum  = W * (A * W + C * B) + D * E;
    float wDen  = W * (A * W + B)     + D * F;
    float ws    = wNum / wDen - E / F;
    return mapped / vec3(ws);
}

// ACES filmic (Hill 2017 fitted approximation).
vec3 tonemapACES(vec3 c) {
    const float a = 2.51, b = 0.03, k = 2.43, l = 0.59, m = 0.14;
    vec3 num = c * (a * c + vec3(b));
    vec3 den = c * (k * c + vec3(l)) + vec3(m);
    return saturate3(num / den);
}

// ID 5 retains production's per-channel AgX log-sigmoid polynomial. The
// matrix-based looks below are distinct curves with their own stable IDs.
vec3 tonemapAGX(vec3 c) {
    const float minLog  = -12.47393;
    const float maxLog  =   4.026069;
    const float invSpan = 1.0 / (maxLog - minLog);

    vec3 lg;
    lg.x = (clamp(log2(max(c.x, 1.0e-12)), minLog, maxLog) - minLog) * invSpan;
    lg.y = (clamp(log2(max(c.y, 1.0e-12)), minLog, maxLog) - minLog) * invSpan;
    lg.z = (clamp(log2(max(c.z, 1.0e-12)), minLog, maxLog) - minLog) * invSpan;

    vec3 v2 = lg * lg;
    vec3 v4 = v2 * v2;
    vec3 r =
          15.5    * v4 * v2
        - 40.14   * v4 * lg
        + 31.96   * v4
        -  6.868  * v2 * lg
        +  0.4298 * v2
        +  0.1191 * lg
        -  0.00232;
    return saturate3(r);
}

// AGX Full (Sobotka 2022, 3x3 Rec.709 Inset -> Log2 Sigmoid -> 3x3 Outset -> linear sRGB):
vec3 tonemapAGXFull(vec3 c) {
    vec3 pos = max(c, vec3(0.0));
    const mat3 agxInset = mat3(
        0.842479062253094,  0.0423282422610123, 0.0423756549057051,
        0.0784335999999992, 0.878468636469772,  0.0784336,
        0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    const mat3 agxOutset = mat3(
         1.19687900512017,   -0.0528968517574562, -0.0529716355144438,
        -0.0980208811401368,  1.15190312990417,   -0.0980434501171241,
        -0.0990297440797205, -0.0989611768448433,  1.15107367264116);
    vec3 inset  = agxInset * pos;
    vec3 sig    = tonemapAGX(inset);
    vec3 outset = saturate3(agxOutset * sig);
    return pow(outset, vec3(2.2));
}

// AgX: linear Rec.709 -> Rec.2020 -> inset -> log/contrast -> look ->
// outset -> linear Rec.2020 -> linear Rec.709. The fit alone is not AgX:
// cross-channel transforms supply highlight desaturation, and the 2.2 power
// linearizes its display signal before our ONE final sRGB output encoding.
// Matrix/reference lineage: Blender AgX via Filament / three.js.
// https://github.com/mrdoob/three.js/blob/dev/src/renderers/shaders/ShaderChunk/tonemapping_pars_fragment.glsl.js
vec3 agxContrastSignal(vec3 c) {
    const mat3 rec709To2020 = mat3(
        vec3(0.6274, 0.0691, 0.0164),
        vec3(0.3293, 0.9195, 0.0880),
        vec3(0.0433, 0.0113, 0.8956));
    const mat3 inset = mat3(
        vec3(0.8566271533, 0.1373189729, 0.1118982130),
        vec3(0.0951212405, 0.7612419906, 0.0767994186),
        vec3(0.0482516061, 0.1014390365, 0.8113023684));
    const float minLog = -12.47393;
    const float maxLog = 4.026069;
    vec3 encoded = inset * (rec709To2020 * max(c, vec3(0.0)));
    vec3 lg = clamp((log2(max(encoded, vec3(1.0e-10))) - minLog)
                    / (maxLog - minLog), vec3(0.0), vec3(1.0));
    vec3 v2 = lg * lg;
    vec3 v4 = v2 * v2;
    return saturate3(15.5 * v4 * v2 - 40.14 * v4 * lg + 31.96 * v4
                   - 6.868 * v2 * lg + 0.4298 * v2 + 0.1191 * lg - 0.00232);
}

vec3 agxLinearOutput(vec3 signal) {
    const mat3 outset = mat3(
        vec3(1.1271005818, -0.1413297635, -0.1413297635),
        vec3(-0.1106066431, 1.1578237022, -0.1106066431),
        vec3(-0.0164939387, -0.0164939387, 1.2519364066));
    const mat3 rec2020To709 = mat3(
        vec3(1.6605, -0.1246, -0.0182),
        vec3(-0.5876, 1.1329, -0.1006),
        vec3(-0.0728, -0.0083, 1.1187));
    vec3 linear2020 = pow(max(outset * signal, vec3(0.0)), vec3(2.2));
    return saturate3(rec2020To709 * linear2020);
}

// Khronos PBR Neutral (2024): dark-offset compensation followed by a
// hue-preserving highlight shoulder. Input/output are linear Rec.709.
// https://github.com/KhronosGroup/ToneMapping/blob/main/PBR_Neutral/pbrNeutral.glsl
vec3 tonemapPBRNeutral(vec3 c) {
    c = max(c, vec3(0.0));
    const float startCompression = 0.8 - 0.04;
    const float desaturation = 0.15;

    float x = min(c.r, min(c.g, c.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    vec3 color = c - vec3(offset);

    float peak = max(color.r, max(color.g, color.b));
    if (peak < startCompression) return saturate3(color);

    float d = 1.0 - startCompression;
    float newPeak = 1.0 - d * d / (peak + d - startCompression);
    color *= newPeak / peak;

    float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return saturate3(mix(color, vec3(newPeak), g));
}

// Keep the existing 1.35-power / 1.3-chroma Punchy recipe, applied in the
// AgX contrast signal BEFORE outset/linearization rather than to linear RGB.
vec3 tonemapAGXPunchy(vec3 c) {
    vec3 base = agxContrastSignal(c);
    vec3 contrasted = pow(max(base, vec3(0.0)), vec3(1.35));
    float luma = dot(contrasted, vec3(0.2126, 0.7152, 0.0722));
    return agxLinearOutput(vec3(luma) + (contrasted - vec3(luma)) * 1.3);
}

// Dispatch mgfx::pbr::TonemapCurve IDs → curve function.
// Runtime UBO/push values select a uniform branch. Passing a specialization
// constant (as present_direct.glsl does for Engine-owned direct pipelines)
// instead exposes the curve choice at pipeline creation.
// Stable IDs: 0=Linear 1=Reinhard 2=Hejl 3=U2 4=ACES 5=AGX
// 6=PBRNeutral 7=AGXPunchy 8=AGX_Full.
vec3 dispatchTonemap(vec3 c, int id) {
    switch (id) {
        case 0: return tonemapLinear(c);
        case 1: return tonemapReinhard(c);
        case 2: return tonemapHejl(c);
        case 3: return tonemapU2(c);
        case 5: return tonemapAGX(c);
        case 6: return tonemapPBRNeutral(c);
        case 7: return tonemapAGXPunchy(c);
        case 8: return tonemapAGXFull(c);
        default: return tonemapACES(c);   // 4 = ACES, also the safe default
    }
}

#endif  // MGFX_SHADERS_LIB_TONEMAP_GLSL
