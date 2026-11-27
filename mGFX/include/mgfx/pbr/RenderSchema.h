// mgfx/pbr/RenderSchema.h — canonical CPU/GPU UBO ABI for the renderer.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// This is the single source of truth for the *shape* of every per-view
// and per-material UBO that mGFX shaders read. Drift between the C++
// struct and the GLSL `layout(std140) uniform { ... }` block is the most
// common source of "the lighting works in the host BRDF test but the
// shader sees garbage" bugs — so we lock the layout with static_assert.
//
// std140 rules we respect:
//   - vec3 occupies 12 bytes but aligns/strides as vec4 (16 B)
//   - we therefore *never* expose a bare vec3 in a UBO; every vec3 is
//     paired with a 4th float that carries something useful (or a named
//     `_pad`). This means `sizeof(struct) == GPU_size` by construction.
//   - mat4 is 64 bytes (4 × vec4), no padding
//
// Layouts mirror `src/rendering/vulkan/RenderSchema.h` exactly so a future
// integration test can compile both shaders and validate bit-for-bit.
//
// Bindings:
//   set 0 = per-view  (atmosphere, lights, view, IBL, shadow)
//   set 1 = per-material  (scalars + 18 implemented texture slots — every
//          KHR-extension texture slot in `kMaterialTextureSlots` is now live,
//          including KHR_materials_clearcoat normal/factor/roughness)
//
// Push constants:
//   MeshPushConstantBlock        — 112 B (mesh.{vert,frag}, shadow.vert)
//   PostProcessPushConstantBlock —  72 B (post.frag)
//   BloomPushConstantBlock       —  32 B (bloom.frag)
//   TextPushConstantBlock        —  16 B (text.frag)
// ───────────────────────────────────────────────────────────────────────────
#pragma once

#include <cstddef>
#include <cstdint>

#include "mgfx/math/Types.h"
#include "mgfx/pbr/Atmosphere.h"
#include "mgfx/pbr/Light.h"
#include "mgfx/pbr/CameraSnapshot.h"

namespace mgfx::pbr {

// ─── Set & binding indices ────────────────────────────────────────────────
// Set 0: per-view (atmosphere + lights + view + shadow + scene + IBL)
inline constexpr std::uint32_t kViewSet                  = 0;
inline constexpr std::uint32_t kAtmosphereBinding        = 0;
inline constexpr std::uint32_t kLightsBinding            = 1;
inline constexpr std::uint32_t kViewBinding              = 2;
inline constexpr std::uint32_t kShadowMapBinding         = 3;
inline constexpr std::uint32_t kOpaqueSceneMapBinding    = 4;
inline constexpr std::uint32_t kEnvIrradianceBinding     = 5;
inline constexpr std::uint32_t kEnvRadianceBinding       = 6;
// Phase 3.7+ — real prefiltered cubemap IBL (gated on
// `quality.envIBLEnabled`). The host engine bakes:
//   * irradiance: kEnvIrradianceSize² × 6 faces, single mip,
//                  cosine-weighted hemisphere integration of the analytical
//                  atmosphere. ~24 KB at 32×32 RGBA16F.
//   * radiance:   kEnvRadianceSize² × 6 faces, kEnvRadianceMips levels,
//                  GGX-importance-sampled prefilter at roughness =
//                  mipLevel / (mipLevels-1). ~525 KB at 128×128 RGBA16F
//                  with 6 mips (128² + 64² + 32² + 16² + 8² + 4²).
// Sized to land inside a single staging-buffer upload (≤ 1 MB total) so
// the bake stays a one-shot vkCmdCopyBufferToImage during init / atmosphere
// change. Bumping kEnvRadianceSize past 512 risks staging-buffer pressure;
// the LOD chain caps roughness response well below that anyway.
inline constexpr std::uint32_t kEnvIrradianceSize        = 32;
inline constexpr std::uint32_t kEnvRadianceSize          = 128;
inline constexpr std::uint32_t kEnvRadianceMips          = 6;   // log2(128)+1 - capped at 6
// Phase 3.2 — multi-light shadow atlas (single 2D image, 2×2 quadrant tiles).
// One combined-image-sampler binding; the per-light tile index lives in the
// LightsBlock entry's areaUp.w slot, the per-light light-space matrix lives
// in ViewBlock.shadowLightMatrices[]. mesh.frag samples the atlas with a
// tile-relative UV transform; shadow.vert reuses the same pipeline as the
// cascade pass with `shadowMatrixSpace == 1`.
inline constexpr std::uint32_t kShadowAtlasBinding       = 7;
inline constexpr std::uint32_t kJointBufferBinding       = 8;
inline constexpr std::uint32_t kClusterGridBinding       = 9;
inline constexpr std::uint32_t kClusterIndicesBinding    = 10;
inline constexpr std::uint32_t kVolumetricFogBinding     = 11;
inline constexpr std::uint32_t kContactShadowsBinding    = 12;
// Previous accepted rigid model matrices for motion-vector reprojection.
// This is renderer-local observation state, not scientific continuation.
inline constexpr std::uint32_t kTemporalRigidBinding      = 13;
inline constexpr std::uint32_t kOpaqueDepthMapBinding     = 14;
inline constexpr std::uint32_t kPlanarReflectionMapBinding = 15;
inline constexpr std::uint32_t kPlanarReflectionParamsBinding = 16;
inline constexpr std::uint32_t kWaterReceiverVerticesBinding = 17;
inline constexpr std::uint32_t kWaterReceiverIndicesBinding = 18;
inline constexpr std::uint32_t kFragmentShadingRateBinding = 19;

// Set 1: per-material
//
// Shipped descriptor surface today: scalars + eighteen material samplers.
// Seventeen come from the scene/glTF material surface (5 core + 12 KHR
// extension maps); binding 18 is the engine's optional height/POM map.
// Every binding constant below is live. Add a scene/KHR slot by appending it
// here, in the scene translation table, in `Engine`'s descriptor `wires[]`,
// and in mesh.frag. Height remains engine/material-local until the CPU scene
// schema deliberately gains an authored height-map contract.
inline constexpr std::uint32_t kMaterialSet              = 1;
inline constexpr std::uint32_t kMaterialScalarsBinding   = 0;
inline constexpr std::uint32_t kAlbedoBinding            = 1;
inline constexpr std::uint32_t kNormalBinding            = 2;
inline constexpr std::uint32_t kMraoBinding              = 3;
inline constexpr std::uint32_t kEmissiveBinding          = 4;
inline constexpr std::uint32_t kOcclusionBinding         = 5;
inline constexpr std::uint32_t kImplementedMaterialTextureSamplerCount = 18;

// Live KHR material texture binding indices. All of these are wired end-to-end
// (Engine layout, descriptor writes, mesh.frag sampler decls, validator
// contract). Adding a new KHR slot = append a new constant, append to
// `kMaterialTextureSlots` as Implemented, append a `wires[]` row, and
// declare the sampler in mesh.frag. The drift-fence below catches any
// inconsistency at compile time.
inline constexpr std::uint32_t kTransmissionBinding      = 6;
inline constexpr std::uint32_t kSpecularBinding          = 7;
inline constexpr std::uint32_t kSpecularColorBinding     = 8;
inline constexpr std::uint32_t kThicknessBinding         = 9;
inline constexpr std::uint32_t kIridescenceBinding       = 10;
inline constexpr std::uint32_t kIridescenceThicknessBinding = 11;
// KHR_materials_sheen — Velvet/fabric retroreflective lobe.
//   sheenColor:     sRGB-encoded RGB tint (per spec). White stub at sRGB
//                    sample = (1,1,1) → identity multiply against UBO factor.
//   sheenRoughness: linear, alpha-channel scalar that multiplies the UBO
//                    `sheenRoughnessFactor`. White stub at A=1 → identity.
inline constexpr std::uint32_t kSheenColorBinding        = 12;
inline constexpr std::uint32_t kSheenRoughnessBinding    = 13;
// KHR_materials_clearcoat — lacquer / protective top coat over base material.
//   clearcoat:          linear, R = clearcoatFactor multiplier.
//                        White stub (R=1) → UBO factor passes through unchanged.
//   clearcoatRoughness: linear, G = clearcoatRoughnessFactor multiplier.
//                        White stub (G=1) → UBO roughness passes through unchanged.
//   clearcoatNormal:    linear, RGB tangent-space normal map. Sampled in the
//                        same TBN as the base normal (per KHR spec); the
//                        clearcoat lobe uses the perturbed normal while the
//                        base lobe continues to use the base-normal map.
//                        Neutral-normal stub (0,0,1) → Ncc = N → identity bypass.
inline constexpr std::uint32_t kClearcoatBinding          = 14;
inline constexpr std::uint32_t kClearcoatRoughnessBinding = 15;
inline constexpr std::uint32_t kClearcoatNormalBinding    = 16;
// KHR_materials_anisotropy — per-texel direction + strength modulation.
//   R, G: decode XY direction vector via `dir = (rg * 2 - 1)`; rotation
//         offset = `atan(dir.y, dir.x)`, added to the scalar anisoRotation.
//   B:    linear multiplier on the scalar anisotropyStrength.
//   Stub = m_anisotropyNeutral (RGBA8_UNORM 255,128,255,255): R=1, G≈0.502 →
//         `atan(0.004, 1.0) ≈ 0 rad`; B=1 → strength×1.0. Identity bypass.
//   m_whiteLinear is wrong here: R=G=1 → `atan(1,1) = π/4` (45° spurious).
inline constexpr std::uint32_t kAnisotropyBinding          = 17;
// Phase 21.0 — Parallax Occlusion Mapping
//   height: linear, R = height map for raymarching.
//           Stub = m_whiteLinear (R=1) or m_blackLinear.
inline constexpr std::uint32_t kHeightBinding              = 18;

enum class MaterialTextureSlotState : std::uint8_t {
    Implemented,
    Reserved,
};

struct MaterialTextureSlotInfo {
    std::uint32_t            binding;
    const char*              name;
    MaterialTextureSlotState state;
};

// One ordered inventory of the per-material texture binding namespace. Tools
// and validators can reason over this table instead of rediscovering which
// binding numbers are live today and which are reserved future ABI slots.
inline constexpr MaterialTextureSlotInfo kMaterialTextureSlots[] = {
    { kAlbedoBinding,               "albedo",
      MaterialTextureSlotState::Implemented },
    { kNormalBinding,               "normal",
      MaterialTextureSlotState::Implemented },
    { kMraoBinding,                 "metallic-roughness",
      MaterialTextureSlotState::Implemented },
    { kEmissiveBinding,             "emissive",
      MaterialTextureSlotState::Implemented },
    { kOcclusionBinding,            "occlusion",
      MaterialTextureSlotState::Implemented },
    { kTransmissionBinding,         "transmission",
      MaterialTextureSlotState::Implemented },
    { kSpecularBinding,             "specular",
      MaterialTextureSlotState::Implemented },
    { kSpecularColorBinding,        "specularColor",
      MaterialTextureSlotState::Implemented },
    { kThicknessBinding,            "thickness",
      MaterialTextureSlotState::Implemented },
    { kIridescenceBinding,          "iridescence",
      MaterialTextureSlotState::Implemented },
    { kIridescenceThicknessBinding, "iridescenceThickness",
      MaterialTextureSlotState::Implemented },
    { kSheenColorBinding,           "sheenColor",
      MaterialTextureSlotState::Implemented },
    { kSheenRoughnessBinding,       "sheenRoughness",
      MaterialTextureSlotState::Implemented },
    { kClearcoatBinding,            "clearcoat",
      MaterialTextureSlotState::Implemented },
    { kClearcoatRoughnessBinding,   "clearcoatRoughness",
      MaterialTextureSlotState::Implemented },
    { kClearcoatNormalBinding,      "clearcoatNormal",
      MaterialTextureSlotState::Implemented },
    { kAnisotropyBinding,           "anisotropy",
      MaterialTextureSlotState::Implemented },
    { kHeightBinding,               "height",
      MaterialTextureSlotState::Implemented },
};

constexpr std::uint32_t implementedMaterialTextureSlotCount() noexcept {
    std::uint32_t n = 0;
    for (const auto& slot : kMaterialTextureSlots) {
        if (slot.state == MaterialTextureSlotState::Implemented) ++n;
    }
    return n;
}
constexpr bool materialTextureSlotBindingsContiguous() noexcept {
    std::uint32_t expectedBinding = kAlbedoBinding;
    for (const auto& slot : kMaterialTextureSlots) {
        if (slot.binding != expectedBinding || slot.name == nullptr || slot.name[0] == '\0') {
            return false;
        }
        ++expectedBinding;
    }
    return expectedBinding == kAlbedoBinding + kImplementedMaterialTextureSamplerCount;
}
static_assert(implementedMaterialTextureSlotCount() ==
              kImplementedMaterialTextureSamplerCount,
              "implemented material texture slot count drift");
static_assert(materialTextureSlotBindingsContiguous(),
              "kMaterialTextureSlots binding indices must be contiguous [kAlbedoBinding..kHeightBinding]");


// ─── Push constants: MeshPushConstantBlock ────────────────────────────────
// 112 bytes, vert+frag visible, mirrors original ABI + 16B extraData payload.
//
// `shadowCascadeIdx` is meaningful only in the shadow pipeline. The shadow
// pass dispatches `kNumShadowCascades` invocations for the directional
// cascades (idx = 0..N-1, space=cascade) followed by up to
// `kMaxShadowedLights` invocations for the atlas-shadowed lights
// (idx = 0..M-1, space=atlas). shadow.vert picks its matrix from either
// `view.lightSpaceMatrices` or `view.shadowLightMatrices` depending on
// `shadowMatrixSpace`. The mesh pipeline ignores both fields (selection
// there is fragment-side: cascades by view-space depth, atlas tiles by
// per-light index in `GPULightBlock::areaUp.w`).
//
// Binary layout is unchanged from the old `_pad0` / `_pad1` slots, so
// existing demos that zero-init MeshPushConstantBlock keep working — zero
// in both fields means "first cascade", which the cube demo's identity
// matrices already paper over to a silent no-op.
// Dedicated InlineUnlit fragments reinterpret bytes80..95 as material RGBA
// and bytes96..111 as emission RGBA via UnlitMaterialPush.h/unlit_material.glsl.
// Their vertex shaders consume only modelMatrix/baseColor. General mesh and
// shadow pipelines retain the metadata semantics below and the same range.
struct MeshPushConstantBlock {
    math::mat4    modelMatrix;        // 64 B world-from-local
    math::vec4    baseColor;          // 16 B per-draw RGBA tint (linear)
    std::uint32_t renderMode;         //  4 B enum (RenderMode)
    union {
        std::uint32_t shadowCascadeIdx;       //  4 B  (shadow pipeline: matrix index)
        std::uint32_t temporalTransformIndex; //  4 B  (mesh pipeline: previous rigid transform index)
    };
    std::uint32_t shadowMatrixSpace;  //  4 B  (shadow pipeline only — 0=cascade, 1=atlas)
    std::uint32_t featureFlags;       //  4 B  bitfield (refraction, wind sway, etc.)
    math::vec4    extraData;          // 16 B procedural/feature-tagged payload
};
static_assert(sizeof(MeshPushConstantBlock) == 112,
              "MeshPushConstantBlock ABI drift");
static_assert(offsetof(MeshPushConstantBlock, extraData) == 96,
              "MeshPushConstantBlock feature payload offset drift");

// Convenience: the two valid values of `shadowMatrixSpace`. The shadow
// pipeline reads `view.lightSpaceMatrices` for cascade space, and
// `view.shadowLightMatrices` for atlas space.
inline constexpr std::uint32_t kShadowMatrixSpaceCascade = 0u;
inline constexpr std::uint32_t kShadowMatrixSpaceAtlas   = 1u;

// ─── Post-process: PostProcessPushConstantBlock ───────────────────────────
// 72 bytes, fragment-only, used by shaders/post.frag.
//
// `curveId` is `static_cast<std::int32_t>(pbr::TonemapCurve)`; the GPU
// dispatcher in post.frag must agree per-id with mgfx::pbr::toneMap (host).
// `exposure` is a linear pre-multiply applied before the curve.
//
// `bloomStrength` is the linear weight applied to the bloom mip-0 sample
// (binding 1) at additive composite, *before* exposure + tonemap. 0 fully
// disables bloom even with the chain still resident — Engine sets this to
// 0 when `Config::bloomEnabled = false` so the same pipeline serves both.
//
// Vignette (post-tonemap, display-referred): the shader applies a smooth
// radial darken centred on the framebuffer. `vignetteStrength` is the
// per-corner darkening factor in [0..1] (0 = bypass, 1 = corners go black).
// `vignetteInner` and `vignetteOuter` are normalised radii in [0..~1.4]
// where 0 is the centre and ~0.7 is the half-diagonal; the corners darken
// smoothly between them. Engine zeroes `vignetteStrength` when
// `quality.vignetteEnabled = false`, keeping the pipeline single-path.
//
// SSAO / GTAO (Phase 3.5 + Phase 3.7, post slice — switchable kernel):
//   `aoStrength`: linear weight of the resulting darkening (0 = bypass,
//                 1 = full occlusion-driven darken). Engine zeroes this
//                 when `quality.ambientOcclusionEnabled = false`, keeping
//                 the pipeline single-path either way.
//   `aoRadius`:   sample disc / horizon-search scale (≈1.0 default).
//                 Smaller = tighter contact shadows; larger = wider
//                 ambient-obscurance feel.
//   `aoMode`:     kernel select. 0 = depth-only Vogel disc (Phase 3.5
//                 baseline — cheap, no normal needed). 1 = GTAO-family
//                 normal-aware kernel (Phase 3.7 — consumes the normal
//                 G-buffer at binding 3, rejects taps below the tangent
//                 plane, weights occluders by their angle to the surface).
//                 The post.frag dispatches on this id; both kernels read
//                 the same `aoStrength`/`aoRadius` so toggling at runtime
//                 is one push update with no pipeline rebuild.
//
// SSR (Phase 3.6, world-space post slice): the shader samples the normal
// G-buffer (binding 3), reconstructs world-space position via the view
// UBO's `invViewProjection`, computes a reflection vector, and ray-marches
// in world space — projecting each step back to screen-UV via
// `viewProjection` to compare against the sampled depth. `ssrStrength`
// gates the contribution (0 = bypass — the mix() collapses to identity).
// `ssrMaxRoughness` fades the reflection out as roughness increases (rough
// surfaces don't read as cleanly mirrored — and the kernel doesn't yet
// blur, so high-roughness reflections look noisy without this clamp).
// `ssrThickness` is the depth tolerance at which a march step "hits"
// (NDC depth units [0,1]; ≈0.002 for znear=0.1 zfar=100). `ssrMaxStepsF` is
// the max ray-march iteration count carried as float for std430 alignment;
// the shader floors it to int. `ssrStepSize` is the per-iteration world-
// space stride; together with `ssrMaxStepsF` it defines the maximum
// reflection ray length. `ssrFadeEdge` smooths reflections at the edge of
// the screen so off-screen rays don't suddenly clamp to the swapchain
// border (≈0.1 = inner 90% of the screen at full strength).
// `ssrRoughBlur` (Phase 3.7+) gates the roughness-aware mip blur; when
// > 0, post.frag mixes the sharp HDR sample at the SSR hit with a
// `textureLod`-fetched bloom-chain sample at a level proportional to
// the surface roughness, so glossier-than-mirror surfaces produce
// softer reflections rather than a flat fade-to-zero. The bloom chain
// is bright-pass-thresholded so the blur emphasizes the bright sources
// in the reflected scene — visually convincing on HDR/atmosphere
// scenes; a future "scene-mip-chain" upgrade would feed full-scene
// blur instead. 0 = bit-identical bypass.
//
// FXAA (Phase 3.7+, post-tonemap fast-approximate AA): the shader runs a
// luma-based edge detector on the *tonemapped* result and blends one
// sub-pixel offset along the perpendicular of the detected edge. Gated by
// `fxaaStrength` — when 0, the function early-returns the unmodified
// tonemapped colour (bit-identical bypass). The neighbour samples re-evaluate
// the same hdr→tonemap path the centre fragment used, so FXAA reads the
// final display-referred image without requiring a separate intermediate
// LDR target — single-pass.
//   `fxaaStrength`         — 0 = bypass, 1 = full FXAA blend.
//   `fxaaEdgeThreshold`    — relative luma threshold; the local
//                            (lumaMax - lumaMin) range must exceed this
//                            fraction of lumaMax to count as an edge.
//                            ≈0.166 is the canonical FXAA quality preset.
//   `fxaaEdgeThresholdMin` — absolute luma floor; pixels in dark regions
//                            need this much absolute range before the AA
//                            fires (avoids smoothing dark-area noise).
//                            ≈0.0833 (1/12) is the canonical default.
//   `fxaaSubpix`           — extra sub-pixel blend strength applied via the
//                            average-luma amount; 0 = pure offset blend
//                            (sharp), 1 = maximum subpixel smoothing
//                            (softer; risks over-blur on text). 0.75 is a
//                            calm default that reads as proper AA without
//                            visibly softening high-frequency content.
struct PostProcessPushConstantBlock {
    float         exposure;
    std::int32_t  curveId;
    float         bloomStrength;   // Phase 3.0 slice B — linear additive weight
    float         vignetteStrength;
    float         vignetteInner;
    float         vignetteOuter;
    float         aoStrength;      // Phase 3.5 — 0 = bypass; 1 = full SSAO darken
    float         aoRadius;        // Phase 3.5 — sample disc scale (≈1.0 default)
    float         ssrStrength;     // Phase 3.6 — 0 = bypass; 1 = full SSR mix
    float         ssrMaxRoughness; // Phase 3.6 — fade SSR above this (≈0.6)
    float         ssrThickness;    // Phase 3.6 — hit-depth tolerance (NDC units; ≈0.002)
    float         ssrMaxStepsF;    // Phase 3.6 — max march iterations (float-packed)
    float         ssrStepSize;     // Phase 3.6 — per-iteration world stride (≈0.25 wu)
    float         ssrFadeEdge;     // Phase 3.6 — screen-edge fade band (≈0.1)
    std::int32_t  aoMode;          // Phase 3.7 — 0 = depth-only SSAO, 1 = GTAO
    float         ssrRoughBlur;    // Phase 3.7+ — 0 = bypass; 1 = full mip blur
    math::vec2    viewportOrigin{0.0f, 0.0f}; // actual draw offset in pixels
};

struct PostProcessSettingsUBO {
    float         ssgiStrength;    // Phase 13.0 — SSGI
    float         ssgiRadius;
    std::int32_t  ssgiMaxSteps;
    std::int32_t  ssgiEnabled;
    float         fxaaStrength;        // Phase 3.7+ — 0 = bypass; 1 = full FXAA blend
    float         fxaaEdgeThreshold;   // Phase 3.7+ — relative luma edge threshold (≈0.166)
    float         fxaaEdgeThresholdMin;// Phase 3.7+ — absolute luma floor (≈0.0833)
    float         fxaaSubpix;          // Phase 3.7+ — subpixel blend strength [0..1] (≈0.75)
    float         chromaticAberrationStrength; // Phase 3.9 — Chromatic Aberration
    float         _reservedPost0; // Reserved scalar: preserve subsequent GPU offsets.
    float         time;              // Phase 3.9 — Time for animated noise
    float         lensFlareStrength; // Phase 4.0 — Lens Flare
    float         lensFlareThreshold;
    std::int32_t  lensFlareGhosts;
    float         lensFlareHaloWidth;
    float         dofStrength;       // Phase 4.1 — Depth of Field
    float         dofFocusDistance;
    float         dofFocusRange;
    float         dofBlurRadius;
    float         godRaysStrength;   // Phase 4.2 — Screen Space God Rays
    float         outlineStrength;   // Phase 4.4 — Screen Space Stylized Outlines
    float         outlineThickness;
    float         outlineDepthThreshold;
    float         outlineNormalThreshold;
    math::vec4    outlineColor;
    float         retroCrtStrength;  // Phase 4.5 — Retro CRT Effect
    float         kuwaharaStrength;  // Phase 10.0 — Kuwahara Filter
    float         kuwaharaRadius;
    float         _pad_nv0;          // std430 alignment for vec4
    math::vec4    nightVisionColorAndStrength; // Phase 12.0 — rgb=color, a=strength
    float         scannerVisionRadius;         // Phase 14.0 — Scanner Vision (Pulse Ping)
    float         scannerVisionThickness;
    float         _pad_scanner0;               // std140 aligns the following vec4 to 16;
    float         _pad_scanner1;               // this struct is packed, so pad explicitly
    math::vec4    scannerVisionColor;
    float         contactShadowsStrength;    // Phase 16.0 — SSCS
    float         contactShadowsRayLength;
    std::int32_t  contactShadowsMaxSteps;
    float         contactShadowsThickness;
    float         halationStrength;          // Phase 17.0 - Halation
    float         halationThreshold;
    float         halationRadius;
    std::int32_t  fogMode;                   // FogMode; reuses the existing padding word
    math::vec4    colorGradingSlope;         // Phase 18.0 — ASC CDL Slope
    math::vec4    colorGradingOffset;        // Phase 18.0 — ASC CDL Offset
    math::vec4    colorGradingPower;         // Phase 18.0 — ASC CDL Power
    float         colorGradingSaturation;    // Phase 18.0 — ASC CDL Saturation
    float         colorGradingStrength;      // Phase 18.0 — Mix strength
    float         sharpenStrength;           // Phase 19.0 — CAS Sharpening strength
    float         lensDropletsStrength;      // Phase 20.0 — Screen Space Lens Droplets
    float         causticsStrength;          // Phase 22.0 — Procedural Screen Space Caustics
    float         causticsScale;
    float         causticsSpeed;
    float         _pad_caustics;
    float         thermalVisionStrength;     // Phase 23.0 — Thermal Vision
    float         thermalVisionMinTemp;
    float         thermalVisionMaxTemp;
    float         _pad_thermal;
    float         digitalGlitchStrength;     // Phase 24.0 — Digital Glitch Effect
    float         vhsDistortionStrength;     // Phase 25.0 — VHS Distortion
    float         halftoneStrength;          // Phase 26.0 — Comic Book Halftone Print
    float         halftoneScale;             // Phase 26.0 — Halftone pattern scale
    float         pixelationStrength;        // Phase 27.0 — 8-bit Pixelation / Posterization
    float         pixelationDownscale;       // Phase 27.0 — Downscale factor
    float         posterizationSteps;        // Phase 27.0 — Color palette quantization steps
    float         _pad_pixelation;           // Pad to vec4
    float         asciiArtStrength;          // Phase 28.0 — ASCII Art Effect
    float         asciiArtCharSize;          // Phase 28.0
    float         radialBlurStrength;        // Phase 30.0 — Radial Blur (Action/Speed Blur)
    std::int32_t  radialBlurSteps;           // Phase 30.0
    float         kaleidoscopeStrength;      // Phase 31.0 — Kaleidoscope Effect
    float         kaleidoscopeSegments;      // Phase 31.0
    float         crosshatchStrength;        // Phase 32.0 — Crosshatch Effect
    float         crosshatchSpacing;         // Phase 32.0
    float         heatHazeStrength;          // Phase 33.0 — Screen Space Heat Haze
    float         heatHazeSpeed;             // Phase 33.0
    float         heatHazeScale;             // Phase 33.0
    float         _pad_heathaze;             // Pad to vec4
    float         speedLinesStrength;        // Phase 34.0 — Screen Space Speed Lines
    float         lensFrostStrength;         // Phase 35.0 — Screen Space Lens Frost
    float         lensFrostUVScale;
    float         _pad_speedlines2;
    math::vec4    speedLinesColor;           // Phase 34.0
    float         filmDamageStrength;        // Phase 36.0 — Screen Space Cinematic Film Damage
    float         hologramStrength;          // Phase 37.0 — Screen Space Hologram
    float         hologramScanlineDensity;   // Phase 37.0
    float         hologramScanlineSpeed;     // Phase 37.0
    float         hologramFlicker;           // Phase 37.0
    std::int32_t  colorBlindnessType;        // Phase 38.0 — Screen Space Color Blindness Simulation
    float         colorBlindnessStrength;    // Phase 38.0
    float         _pad_colorblind1;
    float         _pad_colorblind2;
    float         blueprintStrength;         // Phase 39.0 — Screen Space Blueprint Effect
    float         blueprintGridScale;        // Phase 39.0
    float         ditheringStrength;         // Phase 40.0 — Screen Space Dithering Effect
    float         ditheringScale;            // Phase 40.0
    float         _pad_dithering1;
    float         _pad_dithering2;
    float         _pad_dithering3;
    math::vec4    blueprintBackgroundColor;  // Phase 39.0
    math::vec4    blueprintLineColor;        // Phase 39.0
    math::vec4    selectiveColorTarget;      // Phase 41.0 — Screen Space Selective Color
    float         selectiveColorStrength;    // Phase 41.0
    float         selectiveColorTolerance;   // Phase 41.0
    float         synthwaveStrength;         // Phase 42.0 — Screen Space Synthwave Effect
    float         fisheyeStrength;           // Phase 43.0 — Screen Space Fisheye Lens Distortion
    float         tvStaticStrength;          // Phase 44.0 — Screen Space TV Static
    float         _pad_static;               // Pad to vec4 for 44.0
    float         tiltShiftStrength;         // Phase 45.0 — Screen Space Tilt-Shift Effect
    float         tiltShiftFocusLine;        // Phase 45.0
    float         tiltShiftFocusWidth;       // Phase 45.0
    float         stainedGlassStrength;      // Phase 46.0 — Screen Space Stained Glass
    float         stainedGlassCellSize;      // Phase 46.0
    float         stainedGlassEdgeThickness; // Phase 46.0
    float         _pad_stainedglass;         // Pad to vec4 for 46.0
    float         matrixRainStrength;        // Phase 47.0 — Screen Space Matrix Digital Rain
    float         matrixRainSpeed;           // Phase 47.0
    float         matrixRainDensity;         // Phase 47.0
    float         _pad_matrixRain;           // Pad to vec4 for 47.0
    float         pointillismStrength;       // Phase 48.0 — Screen Space Pointillism Stylization
    float         pointillismScale;          // Phase 48.0
    float         pointillismJitter;         // Phase 48.0
    float         _pad_pointillism;          // Pad to vec4 for 48.0
    float         gameboyStrength;           // Phase 49.0 — Screen Space Gameboy Stylization Effect
    float         _pad_gameboy1;
    float         _pad_gameboy2;
    float         _pad_gameboy3;
    float         celShadingStrength;        // Phase 50.0 — Screen Space Cel Shading Stylization Effect
    float         celShadingLevels;          // Phase 50.0
    float         watercolorStrength;        // Phase 51.0 — Screen Space Watercolor Effect
    float         watercolorEdgeBleed;       // Phase 51.0
    float         popArtStrength;            // Phase 52.0 — Screen Space Pop Art Effect
    float         pencilSketchStrength;      // Phase 53.0 — Screen Space Pencil Sketch Effect
    float         pencilSketchResolution;
    float         _pad_popart3;
    float         filmBurnStrength;          // Phase 54.0 — Screen Space Cinematic Film Burn Effect
    float         filmBurnSpeed;             // Phase 54.0
    float         swirlStrength;             // Phase 55.0 — Screen Space Swirl Effect
    float         swirlRadius;
    float         swirlAngle;
    float         colorInvertStrength;       // Phase 56.0 — Screen Space Color Invert Effect
    // Phase 57.0 UBO vignette fields removed: post.frag handles vignette via
    // push constants (Phase 3.4) and its settings block never carried them.
    float         _pad_vignette;             // Pad to vec4 for 58.0
    math::vec4    duotoneColorHigh;          // Phase 58.0 — Screen Space Duotone Effect
    math::vec4    duotoneColorLow;           // Phase 58.0
    float         duotoneStrength;           // Phase 58.0
    float         embossStrength;            // Phase 59.0 — Screen Space Emboss Effect
    float         sobelStrength;             // Phase 60.0 — Screen Space Sobel Effect
    float         ortonStrength;             // Phase 61.0 — Screen Space Orton Effect
    float         bleachBypassStrength;      // Phase 62.0 — Screen Space Bleach Bypass Effect
    float         phosphorMaskStrength;      // Phase 63.0 — Screen Space CRT Phosphor Mask Effect
    float         phosphorMaskScale;
    float         _pad_phosphor;
    float         infraredStrength;          // Phase 64.0 — Screen Space Infrared (Aerochrome) Effect
    float         technicolorStrength;       // Phase 65.0 — Screen Space Technicolor (3-Strip) Effect
    float         _pad_infrared2;
    float         _pad_infrared3;
    float         drunkVisionStrength;       // Phase 66.0 — Drunk Vision Effect
    float         drunkVisionSpeed;
    float         _pad_drunk1;
    float         _pad_drunk2;
    float         drosteStrength;            // Phase 67.0 — Screen Space Droste Effect
    float         drosteZoom;
    float         drosteFrequency;
    float         _pad_droste;
    float         pixelSortStrength;         // Phase 68.0 — Screen Space Pixel Sorting Effect
    float         pixelSortThreshold;
    float         _pad_pixelsort1;
    float         _pad_pixelsort2;
    float         sepiaStrength;             // Phase 69.0 — Screen Space Sepia Effect
    float         solarizeStrength;          // Phase 70.0 — Screen Space Solarize Effect
    float         solarizeThreshold;
    float         underwaterStrength;        // Phase 71.0 — Screen Space Underwater Effect
    float         underwaterSpeed;
    float         underwaterScale;
    float         _pad_underwater1;
    float         _pad_underwater2;
    float         cctvStrength;              // Phase 72.0 — Screen Space CCTV / Security Camera
    float         cctvScanlineDensity;
    float         _pad_cctv1;
    float         _pad_cctv2;
    float         blackHoleStrength;         // Phase 73.0 — Screen Space Black Hole
    float         blackHoleMass;
    math::vec2    blackHolePosition;
    float         harmonicFieldStrength;      // Phase 74.0 — Harmonic Logarithmic Field
    float         harmonicFieldScale;
    float         harmonicFieldSpeed;
    float         _pad_harmonicField;
};
static_assert(sizeof(PostProcessPushConstantBlock) == 72,
              "PostProcessPushConstantBlock ABI drift");
static_assert(offsetof(PostProcessPushConstantBlock, viewportOrigin) == 64,
              "PostProcessPushConstantBlock viewport origin offset drift");
static_assert(sizeof(PostProcessSettingsUBO) == 896,
              "PostProcessSettingsUBO ABI drift");
static_assert(offsetof(PostProcessSettingsUBO, fogMode) ==
              offsetof(PostProcessSettingsUBO, halationRadius) + sizeof(float),
              "Fog mode must reuse the former halation padding word");

// Set 0 in the post pipeline = HDR sampler at binding 0 + bloom mip-0
// sampler at binding 1 + depth sampler at binding 2 (Phase 3.5 SSAO) +
// view-space normal G-buffer sampler at binding 3 (Phase 3.6 SSR).
// The post pipeline composites `hdr + bloom * bloomStrength` before tonemap,
// then modulates by SSAO sampled from the shared swapchain depth view, and
// finally mixes in the SSR reflection sampled from the same HDR target.
// When any consumer is disabled the engine still wires its binding (bloom
// binding stays valid as cleared mip-0; depth binding stays valid as the
// already-written attachment; normals binding stays valid as a 1×1 stub or
// the previous frame's attachment) and the matching push-constant strength
// is zeroed so the post pipeline stays single-path.
inline constexpr std::uint32_t kPostHdrSet         = 0;
inline constexpr std::uint32_t kPostHdrBinding     = 0;
inline constexpr std::uint32_t kPostBloomBinding   = 1;
inline constexpr std::uint32_t kPostDepthBinding   = 2;
inline constexpr std::uint32_t kPostNormalBinding  = 3;
// Phase 3.6 — per-frame ViewBlock UBO bound into the post pipeline so
// post.frag can reconstruct world-pos via invViewProjection. Distinct
// from the mesh-side `kViewBinding` (also = 2) because post set 0 has a
// different layout — these constants address different descriptor sets.
inline constexpr std::uint32_t kPostViewBinding    = 4;
inline constexpr std::uint32_t kPostExposureBinding = 5;
inline constexpr std::uint32_t kPostSettingsBinding = 6;
// Per-frame AtmosphereBlock UBO (same buffer the mesh pass binds at
// view-set binding 0). post.frag composites the analytical-sky gradient
// onto far-depth texels — the scene pass renders geometry only, so the
// sky background has to come from post.
inline constexpr std::uint32_t kPostAtmosphereBinding = 7;
// Transfer-unencoded, display-referred composition at the view's output size.
// Only the resolve stage samples this; composition uses a separate descriptor set.
inline constexpr std::uint32_t kPostComposedBinding = 8;
// Phase G2.3 — 3D froxel volumetric scattering + transmittance LUT (RGBA16F).
// Bound to a 1x1x2 neutral stub (rgb=0, a=1) when VolumetricFogPass is inactive.
inline constexpr std::uint32_t kPostFroxelFogBinding = 9;

// Phase 3.7 — `aoMode` push field dispatcher values. Must agree with
// post.frag's `if (pc.aoMode == 1) ...` dispatch. The host preset / CLI
// path translates `RenderQuality::ambientOcclusionMode` into one of these.
inline constexpr std::int32_t  kAoModeDepth = 0;   // depth-only Vogel disc (Phase 3.5)
inline constexpr std::int32_t  kAoModeGTAO  = 1;   // normal-aware GTAO    (Phase 3.7)

// ─── Bloom: BloomPushConstantBlock (Phase 3.0 slice B) ────────────────────
// 32 bytes, fragment-only, used by shaders/bloom.frag.
//
// One shader services three logical passes via `passId`:
//   0 = bright-pass extract  (HDR → bloom mip 0; soft-knee threshold +
//                              4-tap Karis-weighted firefly suppression)
//   1 = downsample           (bloom mip i-1 → bloom mip i; 13-tap
//                              Bjørge dual filter — Call of Duty: Advanced
//                              Warfare presentation by Jorge Jiménez)
//   2 = upsample             (bloom mip i+1 → bloom mip i; 9-tap tent
//                              filter, host pipeline binds additive blend
//                              so the destination accumulates contributions)
//
// `srcTexelSize` is `(1/srcW, 1/srcH)` for the *source* mip being sampled.
// `intensity` is the per-mip upsample contribution multiplier (host keeps
// it ≤1 so the chain stays energy-conserving across hops).
// `thresholdKnee` is the bright cutoff below which the extract pass clamps
// to black with a soft knee.
struct BloomPushConstantBlock {
    math::vec2    srcTexelSize;     // 1/srcW, 1/srcH
    float         thresholdKnee;
    float         intensity;
    std::int32_t  passId;
    std::int32_t  _pad0;
    std::int32_t  _pad1;
    std::int32_t  _pad2;
};
static_assert(sizeof(BloomPushConstantBlock) == 32,
              "BloomPushConstantBlock ABI drift");

inline constexpr std::int32_t kBloomPassExtract    = 0;
inline constexpr std::int32_t kBloomPassDownsample = 1;
inline constexpr std::int32_t kBloomPassUpsample   = 2;

// Set 0 in the bloom pipeline = single combined-image-sampler at binding 0
// pointing at the *source* mip (HDR for extract, the previous bloom mip
// for down/up). One descriptor set per (frame, source mip).
inline constexpr std::uint32_t kBloomSrcSet     = 0;
inline constexpr std::uint32_t kBloomSrcBinding = 0;

// Cap on bloom mip levels. Default chain runs 5 mips (half-res ladder
// down to ~1/32 of HDR width); 6 is the headroom ceiling so per-frame
// view + descriptor arrays can be sized statically.
inline constexpr std::uint32_t kMaxBloomMips    = 6;

// ─── Text overlay: TextPushConstantBlock ──────────────────────────────────
// 16 bytes, vertex+fragment, used by shaders/text.vert & shaders/text.frag.
// `gammaPow` is the exponent applied to the smoothstep'd alpha before the
// per-glyph color modulates output (1.0 = no adjust). `activeViewMask` gates
// multiview layer emission in text.vert (`(activeViewMask & (1u << gl_ViewIndex)) != 0`).
//
// The text pipeline's set 0 binding 0 is a combined-image-sampler pointing
// at the FontAtlas R8 atlas (mgfx::vk::FontAtlas::image()).
struct TextPushConstantBlock {
    float         gammaPow       = 1.0f;
    std::uint32_t activeViewMask = 0xFFFFFFFFu;
    float         _pad1          = 0.0f;
    float         _pad2          = 0.0f;
};
static_assert(sizeof(TextPushConstantBlock) == 16,
              "TextPushConstantBlock ABI drift");

inline constexpr std::uint32_t kTextAtlasSet     = 0;
inline constexpr std::uint32_t kTextAtlasBinding = 0;

enum class RenderMode : std::uint32_t {
    Full                     = 0,
    DiffuseOnly              = 1,
    Unlit                    = 2,
    ImplicitGBufferInjection = 3
};

// featureFlags bits
//   bit 0 = noShadows        (skip shadow sample even if first directional)
//   bit 1 = alwaysRender     (bypass visibility rejection and far clipping)
//   bit 6 = emissiveScale    (multiply material emissiveStrength by extraData.w)
//   bit 7 = refraction       (sample opaque scene for distortion)
//   bit 8 = windSway         (procedural foliage sway)
//   bit 9  = skinning            (per-vertex joint-palette skin transform)
//   bit 10 = reliefDisplacement  (full InstanceData mesh path only)
//   bit 11 = compactKinetic      (CompactInstanceData deformation path only)
inline constexpr std::uint32_t kFeatureFlagNoShadows     = 1u << 0;
inline constexpr std::uint32_t kFeatureFlagAlwaysRender  = 1u << 1;
// Internal DirectForward push-constant hint: groupModel's upper-left 3x3 is
// positive-determinant uniform-scale orthogonal, allowing MGFX_MESH_AFFINE64
// instances marked kAffine64OrthoUniformBit to skip 3x3 cofactor normal math.
inline constexpr std::uint32_t kFeatureFlagGroupOrthoUniform = 1u << 2;
// Internal pass hint: it.groupModel is the exact 4x4 identity matrix, allowing
// mesh.vert to skip pc.modelMatrix * instModel and use instModel directly.
inline constexpr std::uint32_t kFeatureFlagGroupIdentity = 1u << 3;
inline constexpr std::uint32_t kFeatureFlagEmissiveScale = 1u << 6;
// Phase 3.7+ — translucent fragments with `mat_.normalAlphaIor.z > 1.0`
// sample the captured opaque scene at a screen-space UV distorted by the
// world normal's projected XY (lateral deflection ≈ thickness × (ior − 1)).
// The host engine sets this bit on translucent draws when
// `quality.refractionEnabled = true`; opaque draws never see it. mesh.frag
// gates on the bit AND `ior > 1.001` so legacy translucent surfaces with
// `ior == 1.0` (the GLTF default for "no refraction") keep alpha-blending
// without sampling. Bit-identical bypass when refraction is off.
inline constexpr std::uint32_t kFeatureFlagRefraction = 1u << 7;
inline constexpr std::uint32_t kFeatureFlagWindSway   = 1u << 8;
inline constexpr std::uint32_t kFeatureFlagSkinning   = 1u << 9;
inline constexpr std::uint32_t kFeatureFlagReliefDisplacement = 1u << 10;
inline constexpr std::uint32_t kFeatureFlagEpiSculptKinetic   = 1u << 10;
inline constexpr std::uint32_t kFeatureFlagCompactKinetic     = 1u << 11;
// Mesh vertex path may read one accepted previous rigid transform from set 0.
inline constexpr std::uint32_t kFeatureFlagTemporalRigidHistory = 1u << 11;
// Procedural 2B L3 per-pixel traveling Gaussian soliton pulse along normalized
// arc-length `uv.y` (`extraData.xyz = (wavePhase, pulseAmplitude, invTwoSigmaSq)`).
inline constexpr std::uint32_t kFeatureFlagArcLengthPulse     = 1u << 12;
// ColorObservation: extraData = {exposure, artisticGamma, styleId, -1}.
// OceanColorObservation also sets bit27 and encodes w = -2 - presentationTime.
// Negative tags distinguish the shared ArcLengthPulse bit. Mutually exclusive
// with kinetic, emissive-scale and world-wetness payloads. Mesh RGB only.
inline constexpr std::uint32_t kFeatureFlagColorObservation   = 1u << 12;
// Normalized phase in vertex color.r, with extraData.xyz holding crest phase,
// amplitude, and half-window. Open paths use direct rather than wrapped distance.
// Shared bit 13 selects path travel only without WindSway; with WindSway it
// selects WindGust. Typed draw features reject the ambiguous combination.
inline constexpr std::uint32_t kFeatureFlagPathTravel         = 1u << 13;
// Travelling gust fronts: modulates the bit-8 wind sway amplitude and adds a
// downwind lean g(x,t) that propagates along the wind direction at
// c = 3.75·|wind| m/s (k = 0.16 rad/m). No effect without kFeatureFlagWindSway;
// clear => legacy sway unchanged.
inline constexpr std::uint32_t kFeatureFlagWindGust           = 1u << 13;
inline constexpr std::uint32_t kFeatureFlagPathTravelOpen     = 1u << 14;
// Derived by MeshPass from the actual draw lane, not authored scene state.
// Opaque/MASK fragments that survive alpha testing write full scene coverage.
inline constexpr std::uint32_t kFeatureFlagTranslucentCoverage = 1u << 14;
// Canonical relief only: extraData.w is levels per linear field-luminance unit.
// Observation affects material RGB/emission, never recursive state or alpha.
inline constexpr std::uint32_t kFeatureFlagReliefContours = 1u << 15;
// Requires relief contours. Diagnose signed linear luminance relative to 0.5;
// no new push payload, texture, pass, alpha or mathematical field state.
inline constexpr std::uint32_t kFeatureFlagReliefSignedLuminance = 1u << 16;
// Requires relief contours; emphasize every fourth scalar level using the same
// extraData.w density and field sample. Other levels remain thin/light.
inline constexpr std::uint32_t kFeatureFlagReliefMajorContours = 1u << 17;
// Fast surface-only pelagic water mode: skips screen-space refraction & depth
// raymarching (suppressing `OpaqueSceneCopy` when no other draw refracts) and
// renders sky-reflective 3D wave relief with lightweight alpha-blended side skirts.
inline constexpr std::uint32_t kFeatureFlagWaterSurfaceOnly = 1u << 18;
inline constexpr std::uint32_t kFeatureFlagWaterPelagicTop  = kFeatureFlagWaterSurfaceOnly;
// Switchable tropical lagoon hydro-optical mode: turquoise-aquamarine Beer-Lambert
// red absorption, cyan subsurface wave-crest in-scatter, and balanced grazing sky
// Fresnel reflection so 3D wave slopes and submerged refraction coexist.
inline constexpr std::uint32_t kFeatureFlagWaterLagoonOptics = 1u << 19;
// Opt-in translucent water receiver; the engine admits a reflected scene pass.
inline constexpr std::uint32_t kFeatureFlagPlanarReflection = 1u << 20;
// Internal reflected-view winding correction for originally single-sided meshes.
inline constexpr std::uint32_t kFeatureFlagReflectionSingleSided = 1u << 21;
// Explicit diagnostic payloads on non-skinned meshes; shaders emit unlit RGB.
inline constexpr std::uint32_t kFeatureFlagInspectBody = 1u << 22;
inline constexpr std::uint32_t kFeatureFlagInspectHabitat = 1u << 23;
inline constexpr std::uint32_t kFeatureFlagInspectInstance = 1u << 24;
inline constexpr std::uint32_t kFeatureFlagInspectContactError = 1u << 25;
inline constexpr std::uint32_t kFeatureFlagInspectWetMask = 1u << 26;
// Shared filtered sub-metre normal detail; appearance only, no water displacement.
inline constexpr std::uint32_t kFeatureFlagOceanMicroNormal = 1u << 27;
inline constexpr std::uint32_t kFeatureFlagLayeredTerrain = 1u << 28;
// Typed island water vertices store accepted foam coverage in weights.y.
inline constexpr std::uint32_t kFeatureFlagNativeWaterFoam = 1u << 29;
inline constexpr std::uint32_t kFeatureFlagInspectWaterDepth = 1u << 30;
inline constexpr std::uint32_t kFeatureFlagInspectWaterAge = 1u << 31;

}  // namespace mgfx::pbr
