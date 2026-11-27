#pragma once
//
// mgfx/pbr/CameraSnapshot.h — interpolatable camera pose snapshot + blend primitives
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — why a separate CameraPose alongside Engine::Camera
// ─────────────────────────────────────────────────────────────────────────────
//
// `Engine::Camera` is the app-layer camera descriptor fed to `runFrame`. It
// lives in the engine's public header and carries no interpolation logic.
//
// `CameraPose` is the pbr-layer peer: the same 6-field camera geometry lifted
// into the pbr/ layer (P2) so it can be sequenced by `CameraSchedule` without
// pulling in the engine header. Bridging is one struct copy per frame — the
// cost of the decoupling is a handful of field assignments.
//
//   CameraPose pose = schedule.sample(t);   // pbr/ layer
//   engine.runFrame(Camera{pose.eye, ...}); // app layer — explicit bridge
//
// The copy is intentional. Engine::Camera can grow app-layer concerns (LOD
// bias, jitter offset, tile-list override) without polluting the schedule's
// keyframe data.
//
// ─────────────────────────────────────────────────────────────────────────────
// CONTRACT
// ─────────────────────────────────────────────────────────────────────────────
//
// Pure pbr/ layer (P2). Depends on math/Types.h only. No Vulkan, no engine.
//
// Sentinel discipline (P1):
//   * Default-constructed CameraPose → a safe, finite camera at {0,0,5}
//     looking at the origin along -Z with Y-up. Never NaN, never zero-length
//     view vector — safe to pass into any renderer without a guard.
//   * blendCameras at t=0 → a exactly; at t=1 → b exactly (bit-exact for
//     the fields that do not go through trig: eye, target, znear, zfar).
//     fovYRad and up are clamped/normalized so the "exact" values are the
//     clamped/normalized equivalents — use identical clamped inputs for
//     exact endpoint reproduction in parity tests.
//
// ─────────────────────────────────────────────────────────────────────────────
// MATH NOTE — slerpUnit vs. quat slerp
// ─────────────────────────────────────────────────────────────────────────────
//
// The `up` vector is on S² (the 2-sphere). Slerping it on S² is equivalent to
// slerping the rotation that maps the "neutral" up {0,1,0} to each endpoint
// — but constructing quaternions for a single axis-aligned blend is ceremony
// we don't need. The direct S² slerp formula:
//
//   result = (sin((1-t)·Ω) · a + sin(t·Ω) · b) / sin(Ω)
//
// where Ω = acos(a·b) is exact and avoids a quat round-trip. The two
// degenerate cases are handled explicitly:
//
//   Nearly parallel (dot > 0.9995): sinΩ → 0, so we fall back to
//     normalize(lerp(a,b,t)) — geometrically correct to machine precision.
//
//   Antipodal (dot < -0.9995): no unique great-circle arc exists. We pick
//     one by routing through a canonical perpendicular axis at t=0.5.
//     Rare in practice (camera flipping exactly 180° in up), but handled
//     so schedules never produce NaN.
//
#include "../math/Types.h"

namespace mgfx::pbr {

// Existing desktop view-packing limits, shared with camera framing.
inline constexpr float kMinCameraAspect = 1e-4f;
inline constexpr float kMinCameraFovYRad = math::radians(1.0f);
inline constexpr float kMaxCameraFovYRad = math::radians(179.0f);
inline constexpr float kMinCameraNearPlane = 1e-4f;
inline constexpr float kMinCameraClipSeparation = 1e-2f;
inline constexpr float kMinCameraViewLengthSquared = 1e-8f;
inline constexpr float kMinCameraMatrixDeterminant = 1e-12f;

// ─── Camera pose snapshot ─────────────────────────────────────────────────
//
// A fully-specified camera in world space. Defaults place the eye 5 units
// back along +Z looking at the origin with Y-up — the conventional "looking
// at the scene from the front" position. Safe to use as the sentinel zero
// for CameraSchedule's empty-schedule contract.
//
struct CameraPose {
    math::vec3 eye    = {0.0f, 0.0f,  5.0f};  // world-space camera position
    math::vec3 target = {0.0f, 0.0f,  0.0f};  // world-space look-at point
    math::vec3 up     = {0.0f, 1.0f,  0.0f};  // world-space up vector (should be unit)
    float fovYRad     = 0.872665f;             // vertical FoV in radians ≈ 50°
    float znear       = 0.1f;
    float zfar        = 100.0f;
};

// ─── Slerp on the unit sphere ─────────────────────────────────────────────
//
// Short-arc spherical linear interpolation between two unit vectors.
// Used for the `up` channel in blendCameras — linear interpolation drifts
// off the unit sphere at large angles, causing an implicit length change
// and an arc shortcut that feels like a jerk. Slerp holds unit length and
// constant angular velocity throughout the arc.
//
// t is saturated to [0, 1] internally. a and b should be unit — the function
// does not normalize them (callers are expected to maintain the invariant, and
// CameraPose defaults guarantee it; blendCameras normalizes defensively).
//
// Pure, noexcept.
//
math::vec3 slerpUnit(math::vec3 a, math::vec3 b, float t) noexcept;

// ─── Camera blend primitive ───────────────────────────────────────────────
//
// Blend two CameraPoses at weight t ∈ [0, 1]:
//
//   eye      lerp(a.eye, b.eye, t)                  — world-space position
//   target   lerp(a.target, b.target, t)            — world-space position
//   up       slerpUnit(normalize(a.up), normalize(b.up), t)  — unit sphere
//   fovYRad  lerp, saturated to [1°, 179°] in radians to keep frustum valid
//   znear    lerp, clamped > 0 (prevents z-fight or infinite near)
//   zfar     lerp, clamped > znear (prevents inverted frustum)
//
// t is saturated to [0, 1] internally.
// Pure, noexcept — called on every frame's camera sample path.
//
CameraPose blendCameras(const CameraPose& a, const CameraPose& b, float t) noexcept;

// ─── Cascaded shadow mapping (Phase 3.1) ──────────────────────────────────
// Number of frustum-aligned shadow cascades the engine renders for the first
// directional light. Three is the canonical PSSM count: a near cascade for
// the "hands and chest" volume, a mid cascade for the room/scene, and a
// far cascade for the distant horizon — each at the same shadow-map
// resolution but covering different world-space extents.
//
// Bumping this means: (a) more `mat4` slots in `ViewBlock.lightSpaceMatrices`,
// (b) more elements in `cascadeSplits`, (c) more shadow-image slots in the
// engine's per-frame ShadowTarget, (d) more entries in the descriptor-array
// declared at `kShadowMapBinding`, and (e) a matching `[N]` in the mesh
// shader's `sampler2D shadowMaps[N]`. We pin it at 3 here so all five sites
// stay coupled — change one, fix all five.
inline constexpr std::uint32_t kNumShadowCascades        = 3;

// ─── Multi-light shadow atlas (Phase 3.2) ────────────────────────────────
// Beyond the cascaded shadow stack the engine reserves for the first
// directional light, up to `kMaxShadowedLights` *additional* lights can
// cast shadows by claiming a tile in a single 2×2 quadrant atlas:
//   tile 0 = (0, 0)    tile 1 = (1, 0)
//   tile 2 = (0, 1)    tile 3 = (1, 1)
//
// Each shadowed light owns one `mat4` in `ViewBlock.shadowLightMatrices` and
// stores its tile index in its `GPULightBlock::areaUp.w` slot — the previous
// padding word. mesh.frag samples the atlas at
//   atlasUV = (tile.xy + ndc.xy * 0.5 + 0.5 * 0.5) ÷ 2     // packed form
// (the readable form lives in mesh.frag::sampleShadowAtlas).
//
// Bumping this past 4 requires either a bigger atlas (8 tiles → 4×2 layout)
// or a different tile-packing function — for now four slots covers a key
// directional + one spot + two accent lights, which is what the demos need.
inline constexpr std::uint32_t kMaxShadowedLights        = 4;

// ─── Per-View: ViewBlock ──────────────────────────────────────────────────
// 864 bytes std140 (matches ViewUniformPacker static_assert(sizeof(ViewBlock) == 864)).
//
// `lightSpaceMatrices[i]` is the world-to-cascade-NDC transform for the
// i-th cascade of the first directional light. Identity by default —
// `sampleShadow` in mesh.frag treats out-of-frustum NDC as "lit", so the
// shadow path is silent until the engine writes real cascade matrices.
//
// `shadowLightMatrices[i]` (Phase 3.2) is the world-to-NDC transform for
// the i-th *atlas-shadowed* light. Each entry corresponds to a 2×2 tile
// in the multi-light shadow atlas image (binding 7). Identity by default
// (silent no-op, same as cascades). A light's tile index lives in
// `GPULightBlock::areaUp.w`; mesh.frag transforms NDC → atlas UV using
//   tile = vec2(idx & 1, (idx >> 1) & 1)
//   atlasUV = (tile + 0.5 * (ndc.xy + 1.0)) * 0.5
// so atlas resolution is irrelevant to the shader sample path.
//
// `cascadeSplits.xyz` are the **far** view-space distances of cascades 0..2
// (i.e. cascade i covers `[splits[i-1], splits[i]]`, with splits[-1] taken
// as the camera near plane). They share units with `gl_Position.w` in the
// vertex shader — that's exactly the view-space depth a perspective
// projection writes — so the fragment shader can pick its cascade with a
// chain of `< split` compares without any extra matrix uploads.
//
// `cascadeSplits.w` is reserved for an upcoming "shadow fade" distance:
// fragments past it stop sampling and fall through to "lit". Left zero
// today; the shader treats zero as disabled.
//
// `invViewProjection` (Phase 3.6) is `inverse(viewProjection)`. Used by
// post.frag's SSR pass to reconstruct world-space position from the
// sampled depth buffer:
//   ndc       = vec3(uv * 2 - 1, depth)
//   worldPos4 = invViewProjection * vec4(ndc, 1)
//   worldPos  = worldPos4.xyz / worldPos4.w
// Identity at construction; the engine writes the real inverse each frame
// (mat-inverse is ~80 muls, negligible vs the savings of a CPU-side
// computation over a fragment-side iterative inverse).
//
// `volParams` (Phase 3.7+) packs the volumetric / atmospheric-perspective
// fog control. post.frag's `applyHeightFog` consumes these to mix the
// linear HDR signal toward `volTint.rgb` based on per-fragment world-space
// position (reconstructed via `invViewProjection`).
//   x = strength       — overall fog mix weight in [0..1].
//                        0 = bit-identical bypass (the engine zeroes this
//                        when `quality.volumetricLightingEnabled = false`).
//   y = heightFalloff  — exponential per-meter density coefficient on the
//                        vertical axis. 0 = uniform fog (no height
//                        anisotropy); ~0.05 reads as a calm
//                        ground-hugging mist.
//   z = distanceDensity — linear per-meter density coefficient on the
//                        view-ray distance. 0.02 reads as soft
//                        atmospheric perspective on a 1-50 wu scene.
//   w = baseHeight     — world-space y where the height-falloff envelope
//                        starts; below this y the fog is at full
//                        density, above it the density attenuates by
//                        `exp(-(y - baseHeight) * heightFalloff)`.
//
// `volTint.xyz` is the fog colour in linear RGB (mixed *before* tonemap so
// the curve sees fog-attenuated radiance). `volTint.w` is the procedural
// noise amplitude: 0 = smooth analytic fog; > 0 modulates density by a
// tileable 3-D noise texture so fog gains wispy, layered structure. Engine
// writes this from `quality.volumetricNoiseAmplitude` (Phase 3.7+).
//
// `sunDirParam` (Phase 3.7+ Mie in-scattering) packs the first directional
// light's *to-sun* direction + the Henyey-Greenstein phase anisotropy:
//   xyz = unit vector pointing FROM the scene TOWARD the sun (so
//         `dot(viewDir, sunDir.xyz)` peaks at 1 when looking at the sun).
//   w   = phase-function `g` ∈ (-0.99, 0.99). Positive = forward-scatter
//         (Mie-like; halo around the sun); negative = back-scatter.
//         0 = isotropic. ~0.7 reads as the calm AAA-shipping forward
//         halo without the singular pole problem at |g| → 1.
// Identity at construction (xyz = (0,1,0), w = 0); engine writes the real
// values from the first directional in `setLights`.
//
// `sunColorScatter` packs the in-scattered radiance + its strength gate:
//   xyz = sun colour × radiance (linear RGB; pre-multiplied so post.frag
//         doesn't need to know the host's intensity convention).
//   w   = in-scatter strength ∈ [0..1]. 0 = no in-scattering (only the
//         constant `volTint` contributes to the fog mix). Engine zeroes
//         this when `quality.volumetricLightingEnabled = false` so the
//         entire sun-halo branch is a single early-out — bit-identical
//         bypass.
// The post.frag fog function adds
//   inScatter = sunColor * phase(g, dot(V, sunDir)) * sunColorScatter.w
// to the fog mix tint, so a fragment looking toward the sun reads as a
// soft Mie halo through the same height-fog density envelope. No
// secondary marching, no shadow integration — that's the future
// "volumetric light shafts" upgrade reserved at the same `--volumetric`
// gate.
//
// Why post-pass and not a froxel grid? A 3D froxel volume + temporal
// dithering is the AAA "true volumetric light shafts" path, but it's a
// 4-figure ms cost with shadow-cascade integration. Height fog +
// atmospheric perspective is the AAA *shipping* approach — used by every
// engine for "outdoor scene with depth and mood" — and it composes cleanly
// with the existing depth + ViewBlock infrastructure (no new attachments,
// no new render passes). The §7.3 doc reserves a future "froxel" slice
// behind the same gate.
struct ViewBlock {
    math::mat4 viewProjection;                                // 64 B
    math::mat4 lightSpaceMatrices[kNumShadowCascades];        // 192 B (3 cascades)
    math::mat4 shadowLightMatrices[kMaxShadowedLights];       // 256 B (4 atlas lights)
    math::vec4 cascadeSplits;                                 // 16 B (xyz=far splits)
    math::vec4 eyePosWorld;                                   // 16 B (xyz=eye, w=1)
    math::vec4 shadowAtlasParams;                             // 16 B (x=tileSizeNorm, y=shadowFilterMode(PCF),
                                                              //       z=Stage-1 fill dir (oct 12+12 bit int),
                                                              //       w=Stage-1 fill rgb (1 + rgb888 int; 0 = studio fallback))
    math::mat4 invViewProjection;                             // 64 B (Phase 3.6 SSR)
    math::vec4 volParams;                                     // 16 B (Phase 3.7+ fog)
    math::vec4 volTint;                                       // 16 B (Phase 3.7+ fog rgb + noiseAmplitude)
    math::vec4 sunDirParam;                                   // 16 B (Phase 3.7+ to-sun + phase g)
    math::vec4 sunColorScatter;                               // 16 B (Phase 3.7+ sun rgb * rad + scatter)
    math::vec4 weatherParams;                                 // 16 B (Phase 3.8+ weather: xyz=wetness/rain/snow, w=cloudCoverage)
    math::vec4 windParams;                                    // 16 B (Phase 4.4+ procedural wind sway)
    math::mat4 prevViewProjection;                            // 64 B (Phase 8 TAA)
    math::vec4 jitterParams;                                  // 16 B (Phase 8 TAA: xy=jitter, zw=prevJitter)
    // Direct-forward output stage (mesh.frag MGFX_MESH_DIRECT_OUTPUT; see
    // lib/present_direct.glsl). Tail-appended so every shader that declares a
    // prefix of this block stays valid.
    //   x = exposure (linear multiplier), y = tonemap curve id (as float),
    //   z = normalized display-code amplitude (1/255 = one 8-bit code, 0 = off),
    //   w = reserved.
    math::vec4 presentParams{};                               // 16 B
    math::vec4 gustParams = math::vec4(1.0f, 0.0f, 0.0f, 0.0f); // x=gust strength; default preserves legacy gusts
    math::vec4 previousWindParams{};                          // 16 B
    math::vec4 previousGustParams{};                          // 16 B
    // CPU-precomputed Stage-1 studio directional Key + Fill lighting (MNP-05c).
    // Default .w = -1.0f lets raw ViewBlock{} callers fall back to shader-side
    // sunDirParam / shadowAtlasParams.zw decode; packViewUniformBlock sets
    // .w = 1.0f (authored/normalized sunDirParam) or 0.0f (studio fallback).
    math::vec4 stage1KeyDirValid = math::vec4(0.36214298f, 0.81482171f, 0.45267873f, -1.0f); // 16 B
    math::vec4 stage1KeyColor    = math::vec4(2.2f, 2.112f, 1.936f, 0.0f);                   // 16 B
    math::vec4 stage1FillDir     = math::vec4(-0.49902629f, 0.43664800f, -0.74853943f, 0.0f);// 16 B
    math::vec4 stage1FillColor   = math::vec4(0.396f, 0.4608f, 0.6192f, 0.0f);               // 16 B
    // Single-pass stereo VK_KHR_multiview right-eye transforms (MNP-10; gl_ViewIndex == 1).
    // Mono / gl_ViewIndex == 0 draws read viewProjection / invViewProjection / eyePosWorld;
    // packViewUniformBlock seeds these to eye 0 so standalone ViewBlock callers stay valid.
    math::mat4 rightViewProjection{1.0f};                     // 64 B
    math::mat4 rightInvViewProjection{1.0f};                  // 64 B
    math::vec4 rightEyePosWorld{0.0f, 0.0f, 0.0f, 1.0f};      // 16 B
};
static_assert(sizeof(ViewBlock) == 1072, "ViewBlock std140 drift");

}  // namespace mgfx::pbr
