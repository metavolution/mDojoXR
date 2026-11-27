// shaders/lib/postfx_common.glsl — shared world-pos reconstruction and
// vignette helpers for the mGFX HDR post-process pass.
//
// SCOPE — post.frag-scoped. These functions reference the ViewBlock UBO
// (`view.invViewProjection`) and the Push constant block (`pc.vignette*`).
// They are not standalone-compilable; the including translation unit must
// declare those resources before this file is included. The lib_compile_probe
// does not include post-scoped libs (they compile as part of post.frag).
//
// DEPENDENCIES — the following must be declared before this include:
//   uniform ViewBlock { ... mat4 invViewProjection; ... } view;
//   layout(push_constant) uniform Push { float vignetteStrength;
//                                        float vignetteInner;
//                                        float vignetteOuter; ... } pc;
//
// USAGE — include before postfx_ao.glsl, postfx_ssr.glsl, and postfx_fog.glsl,
// all of which call reconstructWorldPos or use kSsrEps.
//
//   #include "lib/postfx_common.glsl"

#ifndef MGFX_SHADERS_LIB_POSTFX_COMMON_GLSL
#define MGFX_SHADERS_LIB_POSTFX_COMMON_GLSL

// Tiny depth-comparison epsilon. Shared across the SSR and GTAO kernels
// (postfx_ssr.glsl, postfx_ao.glsl) so both see the same numeric floor for
// division guards and ray-position tests. Defined here — once — rather than
// duplicated per kernel.
const float kSsrEps = 1e-4;

// Reconstruct world-space position from a UV + depth sample. Mirrors the
// canonical `wp = invVP * vec4(ndc, 1)` projection inverse, with a tiny
// w-guard so a depth=1.0 sky tap doesn't divide by zero. The sign(w+ε)
// trick keeps reconstruction stable when the inverse projection puts a
// near-clip point at w ≈ 0.
vec3 reconstructWorldPos(vec2 uv, float depth) {
    vec3 ndc  = vec3(uv * 2.0 - 1.0, depth);
    vec4 wp4  = view.invViewProjection * vec4(ndc, 1.0);
    return wp4.xyz / max(abs(wp4.w), kSsrEps) * sign(wp4.w + kSsrEps);
}

// Vignette darken applied in display-referred (post-tonemap) space — a
// smooth radial multiply centred on the framebuffer. `vignetteStrength`
// of 0 yields a uniform 1.0 multiplier (bit-identical bypass). The
// `smoothstep(inner, outer, r)` falloff produces a calm photographic
// vignette without ringing on the edge.
float vignetteFactor(vec2 uv) {
    if (pc.vignetteStrength <= 0.0) return 1.0;
    vec2 d = uv - vec2(0.5);
    // vUV is in framebuffer space; length(d) is radial distance from centre.
    // The half-diagonal of a unit square is sqrt(0.5) ≈ 0.707.
    float r = length(d);
    float t = smoothstep(pc.vignetteInner, pc.vignetteOuter, r);
    return mix(1.0, 1.0 - clamp(pc.vignetteStrength, 0.0, 1.0), t);
}

#endif // MGFX_SHADERS_LIB_POSTFX_COMMON_GLSL
