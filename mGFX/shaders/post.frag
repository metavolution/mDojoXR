// shaders/post.frag — HDR → display-referred tonemap post-pass.
//
// Reads the linear-HDR RGBA16F offscreen color attachment (filled by
// mesh.frag) and writes display-referred RGB to the sRGB swapchain target.
// The framebuffer's sRGB encoder applies the gamma; this shader's job is
// only to map the unbounded HDR signal into [0, 1].
//
// Every curve here is a per-channel near-translation of the host code in
// src/pbr/Tonemap.cpp. The host-side `toneMap(c, curve)` and this GPU
// dispatch must agree per channel — invariant test [4] in the host suite
// covers monotonicity; the matching GPU parity test arrives in a later
// phase. If a curve gets retuned, retune both sides.
//
// Curve dispatch: `pc.curveId` is `static_cast<int>(mgfx::pbr::TonemapCurve)`.
// Numeric values are stable across versions (see Tonemap.h). Don't reorder.

#version 460
#ifndef MGFX_ENABLE_DUOTONE_POST
#define MGFX_ENABLE_DUOTONE_POST 0
#endif
#ifndef MGFX_POST_DUOTONE_LINEAR
#define MGFX_POST_DUOTONE_LINEAR 0
#endif
#ifndef MGFX_ENABLE_BLEACH_BYPASS_POST
#define MGFX_ENABLE_BLEACH_BYPASS_POST 0
#endif
#ifndef MGFX_POST_BLEACH_LUMA_CHROMA
#define MGFX_POST_BLEACH_LUMA_CHROMA 0
#endif
#ifndef MGFX_ENABLE_COLOR_VISION_POST
#define MGFX_ENABLE_COLOR_VISION_POST 0
#endif
#ifndef MGFX_POST_COLORVISION_DISPLAY
#define MGFX_POST_COLORVISION_DISPLAY 0
#endif
#ifndef MGFX_ENABLE_COLOR_INVERT_POST
#define MGFX_ENABLE_COLOR_INVERT_POST 0
#endif
#ifndef MGFX_POST_COLORINVERT_DISPLAY
#define MGFX_POST_COLORINVERT_DISPLAY 0
#endif
#if MGFX_POST_COLORINVERT_DISPLAY && !MGFX_ENABLE_COLOR_INVERT_POST
#error Display color inversion requires the color-invert post recipe
#endif
#if MGFX_ENABLE_COLOR_INVERT_POST && (MGFX_ENABLE_DUOTONE_POST || MGFX_ENABLE_BLEACH_BYPASS_POST || MGFX_ENABLE_COLOR_VISION_POST)
#error Color inversion requires a separate post recipe
#endif
#if MGFX_POST_COLORVISION_DISPLAY && !MGFX_ENABLE_COLOR_VISION_POST
#error Display color-vision preview requires the color-vision post recipe
#endif
#if MGFX_ENABLE_COLOR_VISION_POST && (MGFX_ENABLE_DUOTONE_POST || MGFX_ENABLE_BLEACH_BYPASS_POST)
#error Color-vision preview requires a separate post recipe
#endif
#if MGFX_ENABLE_BLEACH_BYPASS_POST && MGFX_ENABLE_DUOTONE_POST
#error Bleach bypass and duotone require separate post recipes
#endif
#include "lib/scene_coverage.glsl"

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D hdrColor;
// Phase G2.3 — 3D froxel volumetric scattering (.rgb) + transmittance (.a) LUT.
// Bound to a 1x1x2 neutral stub (rgb=0, a=1) when VolumetricFogPass is inactive.
layout(set = 0, binding = 9) uniform sampler3D froxelFogMap;
// Phase 3.0 slice B — bloom mip-0 result; the engine renders a 5-mip
// half-res ladder via shaders/bloom.frag, then samples the upsampled mip 0
// here for the final additive composite. When the engine's bloom is
// disabled the binding stays valid (bound to a black mip-0) and `pc.bloomStrength`
// is 0 — output is bit-identical to the old single-sampler path.
layout(set = 0, binding = 1) uniform sampler2D bloomColor;
// Phase 3.5 — shared swapchain depth attachment, post-store. NEAREST
// sampler so 8 disc taps see exact depth values (LINEAR averages across
// silhouette discontinuities and rings). When `aoStrength == 0` this
// binding stays bound but the SSAO factor collapses to 1.0, so the
// pipeline is single-path with bit-identical bypass when SSAO is off.
layout(set = 0, binding = 2) uniform sampler2D depthMap;
// Phase 3.6 — world-space normal G-buffer + roughness in .a. Written by
// mesh.frag as a 2nd colour attachment of the opaque pass; translucent
// runs in a separate render-pass scope without this attachment, so its
// fragments don't disturb the opaque normals. LINEAR filtering is fine
// here — neighbouring opaque texels share normals well within a disc tap;
// silhouette edges produce a thin transition that reads as soft SSR
// boundary rather than a ring artefact. CLAMP_TO_EDGE keeps off-screen
// taps inert (they get the nearest-edge normal; depth check still rejects
// them via the usual 1.0 sky guard).
layout(set = 0, binding = 3) uniform sampler2D normalMap;

layout(push_constant, std430) uniform Push {
    float exposure;
    int   curveId;
    float bloomStrength;
    float vignetteStrength;   // 0 = bypass; 1 = corners go black
    float vignetteInner;      // smooth-darken inner radius (0..~0.7 = centre..half-diagonal)
    float vignetteOuter;      // smooth-darken outer radius
    float aoStrength;         // 0 = bypass; 1 = full SSAO darken
    float aoRadius;           // sample disc scale (≈1.0 default; ~12-pixel disc at 1080p)
    float ssrStrength;        // Phase 3.6 — 0 = bypass; 1 = full SSR mix
    float ssrMaxRoughness;    // Phase 3.6 — fade SSR above this (≈0.6)
    float ssrThickness;       // Phase 3.6 — hit-depth tolerance (NDC depth units; ≈0.002 for znear=0.1 zfar=100)
    float ssrMaxStepsF;       // Phase 3.6 — max march iterations (float-packed)
    float ssrStepSize;        // Phase 3.6 — per-iteration world-space stride
    float ssrFadeEdge;        // Phase 3.6 — screen-edge fade band (≈0.1)
    int   aoMode;             // Phase 3.7 — 0 = depth-only SSAO, 1 = GTAO
    float ssrRoughBlur;
    vec2  viewportOrigin;     // actual draw offset, matching the host's 64-byte prefix
} pc;

layout(set = 0, binding = 6, std140) uniform PostProcessSettings {
    float ssgiStrength;
    float ssgiRadius;
    int   ssgiMaxSteps;
    int   ssgiEnabled;
    float fxaaStrength;        // Phase 3.7+ — 0 = bypass; 1 = full FXAA blend
    float fxaaEdgeThreshold;   // Phase 3.7+ — relative luma edge threshold (≈0.166)
    float fxaaEdgeThresholdMin;// Phase 3.7+ — absolute luma floor (≈0.0833)
    float fxaaSubpix;          // Phase 3.7+ — subpixel blend strength (≈0.75)
    float chromaticAberrationStrength;
    float _reservedPost0;
    float time;
    float lensFlareStrength;
    float lensFlareThreshold;
    int   lensFlareGhosts;
    float lensFlareHaloWidth;
    float dofStrength;       // Phase 4.1 — Depth of Field
    float dofFocusDistance;
    float dofFocusRange;
    float dofBlurRadius;
    float godRaysStrength;   // Phase 4.2 — Screen Space God Rays
    float outlineStrength;   // Phase 4.4 — Screen Space Stylized Outlines
    float outlineThickness;
    float outlineDepthThreshold;
    float outlineNormalThreshold;
    vec4  outlineColor;
    float retroCrtStrength;
    float kuwaharaStrength;
    float kuwaharaRadius;
    float _pad_nv0;
    vec4  nightVisionColorAndStrength;
    float scannerVisionRadius;
    float scannerVisionThickness;
    vec4  scannerVisionColor;
    float contactShadowsStrength;
    float contactShadowsRayLength;
    int   contactShadowsMaxSteps;
    float contactShadowsThickness;
    float halationStrength;
    float halationThreshold;
    float halationRadius;
    int   fogMode;            // 0=Disabled, 1=Analytical, 2=scheduled Froxel
    vec4  colorGradingSlope;
    vec4  colorGradingOffset;
    vec4  colorGradingPower;
    float colorGradingSaturation;
    float colorGradingStrength;
    float sharpenStrength;
    float lensDropletsStrength;
    float causticsStrength;
    float causticsScale;
    float causticsSpeed;
    float _pad_caustics;
    float thermalVisionStrength;
    float thermalVisionMinTemp;
    float thermalVisionMaxTemp;
    float _pad_thermal;
    float digitalGlitchStrength;
    float vhsDistortionStrength;
    float halftoneStrength;
    float halftoneScale;
    float pixelationStrength;
    float pixelationDownscale;
    float posterizationSteps;
    float _pad_pixelation;
    float asciiArtStrength;
    float asciiArtCharSize;
    float radialBlurStrength;
    int radialBlurSteps;
    float kaleidoscopeStrength;
    float kaleidoscopeSegments;
    float crosshatchStrength;
    float crosshatchSpacing;         // Phase 32.0
    float heatHazeStrength;          // Phase 33.0 — Screen Space Heat Haze
    float heatHazeSpeed;
    float heatHazeScale;
    float _pad_heathaze;
    float speedLinesStrength;        // Phase 34.0
    float lensFrostStrength;         // Phase 35.0
    float lensFrostUVScale;
    float _pad_speedlines2;
    vec4  speedLinesColor;
    float filmDamageStrength;        // Phase 36.0
    float hologramStrength;
    float hologramScanlineDensity;
    float hologramScanlineSpeed;
    float hologramFlicker;
    int   colorBlindnessType;
    float colorBlindnessStrength;
    float _pad_colorblind1;
    float _pad_colorblind2;
    float blueprintStrength;
    float blueprintGridScale;
    float ditheringStrength;
    float ditheringScale;
    float _pad_dithering1;
    float _pad_dithering2;
    float _pad_dithering3;
    
    vec4  blueprintBackgroundColor;
    vec4  blueprintLineColor;
    
    // Phase 41.0
    vec4  selectiveColorTarget;
    float selectiveColorStrength;
    float selectiveColorTolerance;
    float synthwaveStrength;
    float fisheyeStrength;
    float tvStaticStrength;
    float _pad_static;
    float tiltShiftStrength;
    float tiltShiftFocusLine;
    float tiltShiftFocusWidth;
    float stainedGlassStrength;
    float stainedGlassCellSize;
    float stainedGlassEdgeThickness;
    float _pad_stainedglass;
    float matrixRainStrength;
    float matrixRainSpeed;
    float matrixRainDensity;
    float _pad_matrixRain;
    float pointillismStrength;
    float pointillismScale;
    float pointillismJitter;
    float _pad_pointillism;
    float gameboyStrength;
    float _pad_gameboy1;
    float _pad_gameboy2;
    float _pad_gameboy3;
    float celShadingStrength;
    float celShadingLevels;
    float watercolorStrength;
    float watercolorEdgeBleed;
    float popArtStrength;
    float pencilSketchStrength;
    float pencilSketchResolution;
    float _pad_popart3;
    float filmBurnStrength;
    float filmBurnSpeed;
    float swirlStrength;
    float swirlRadius;
    float swirlAngle;
    float colorInvertStrength;
    float _pad_vignette;
    vec4  duotoneColorHigh;
    vec4  duotoneColorLow;
    float duotoneStrength;
    float embossStrength;
    float sobelStrength;
    float ortonStrength;
    float bleachBypassStrength;
    float phosphorMaskStrength;
    float phosphorMaskScale;
    float _pad_phosphor;
    float infraredStrength;
    float technicolorStrength;
    float _pad_infrared2;
    float _pad_infrared3;
    float drunkVisionStrength;
    float drunkVisionSpeed;
    float _pad_drunk1;
    float _pad_drunk2;
    float drosteStrength;
    float drosteZoom;
    float drosteFrequency;
    float _pad_droste;
    float pixelSortStrength;
    float pixelSortThreshold;
    float _pad_pixelsort1;
    float _pad_pixelsort2;
    float sepiaStrength;
    float solarizeStrength;      // Phase 70.0
    float solarizeThreshold;     // Phase 70.0
    float underwaterStrength;    // Phase 71.0
    float underwaterSpeed;       // Phase 71.0
    float underwaterScale;       // Phase 71.0
    float _pad_underwater1;
    float _pad_underwater2;
    float cctvStrength;          // Phase 72.0
    float cctvScanlineDensity;
    float _pad_cctv1;
    float _pad_cctv2;
    float blackHoleStrength;     // Phase 73.0
    float blackHoleMass;
    vec2  blackHolePosition;
    float harmonicFieldStrength; // Phase 74.0
    float harmonicFieldScale;
    float harmonicFieldSpeed;
    float _pad_harmonicField;
} settings;

// Phase 3.6 — ViewBlock for SSR world-pos reconstruction. Mirrors
// `mgfx::pbr::ViewBlock` exactly. We reuse set 0 binding 4 here (a fresh
// slot in the post pipeline's set 0; the engine wires the same per-frame
// view UBO that the mesh pass uses, so no duplicate buffer is allocated).
layout(set = 0, binding = 4, std140) uniform ViewBlock {
    mat4 viewProjection;
    mat4 lightSpaceMatrices[3];
    mat4 shadowLightMatrices[4];
    vec4 cascadeSplits;
    vec4 eyePosWorld;
    vec4 shadowAtlasParams;
    mat4 invViewProjection;
    // Phase 3.7+ — volumetric / atmospheric-perspective fog. Engine writes
    // these every frame; `volParams.x == 0` is the bit-identical bypass
    // (the resolved analytical/froxel observation zeroes disabled strength).
    //   volParams       = (strength, heightFalloff, distanceDensity, baseHeight)
    //   volTint         = (rgb fog colour, w=noiseAmplitude — Phase 3.7+ fog density modulation)
    //   sunDirParam     = (xyz=to-sun unit vec, w=Henyey-Greenstein g ∈ (-1,1))
    //   sunColorScatter = (rgb=sun colour×radiance, w=in-scatter strength ∈ [0,1])
    vec4 volParams;
    vec4 volTint;
    vec4 sunDirParam;
    vec4 sunColorScatter;
    vec4 weatherParams;
    vec4 windParams;
} view;

layout(set = 0, binding = 5, std430) readonly buffer ExposureBlock {
    float currentExposure;
} exposureData;

// Per-frame authored background — same layout as mesh atmosphere, but a
// separate buffer independent of mesh IBL admission. Post owns the sky
// background, evaluated with the canonical analytical gradient onto
// texels whose depth is still at the far-plane clear value.
layout(set = 0, binding = 7, std140) uniform AtmosphereBlock {
    vec4 horizonTint;       // rgb=tint, a=worldRadiance
    vec4 zenithTint;        // rgb=tint, a=pulsePhase
    vec4 atmosControl;      // x=worldRadiance dup, y=pulsePhase dup,
                             // z=rippleIntensity, w=thermalDistortion
    vec4 groundTint;        // rgb=tint, a=reserved
} atmos;

#include "lib/atmosphere.glsl"

// --- Specialization Constants (Slice A + Slice 21 Complete Gating) ---
layout(constant_id = 0) const bool enable_ssgi = false;
layout(constant_id = 1) const bool enable_fxaa = false;
layout(constant_id = 2) const bool enable_chromaticAberration = false;
layout(constant_id = 4) const bool enable_lensFlares = false;
layout(constant_id = 5) const bool enable_depthOfField = false;
layout(constant_id = 6) const bool enable_godRays = false;
layout(constant_id = 7) const bool enable_stylizedOutlines = false;
layout(constant_id = 8) const bool enable_retroCrt = false;
layout(constant_id = 9) const bool enable_kuwaharaFilter = false;
layout(constant_id = 10) const bool enable_nightVision = false;
layout(constant_id = 11) const bool enable_contactShadows = false;
layout(constant_id = 12) const bool enable_cinematicHalation = false;
layout(constant_id = 13) const bool enable_colorGrading = false;
layout(constant_id = 14) const bool enable_scannerVision = false;
layout(constant_id = 15) const bool enable_thermalVision = false;
layout(constant_id = 16) const bool enable_digitalGlitch = false;
layout(constant_id = 17) const bool enable_vhsDistortion = false;
layout(constant_id = 18) const bool enable_halftone = false;
layout(constant_id = 19) const bool enable_pixelation = false;
layout(constant_id = 20) const bool enable_asciiArt = false;
layout(constant_id = 21) const bool enable_radialBlur = false;
layout(constant_id = 22) const bool enable_kaleidoscope = false;
layout(constant_id = 23) const bool enable_crosshatch = false;
layout(constant_id = 24) const bool enable_heatHaze = false;
layout(constant_id = 25) const bool enable_speedLines = false;
layout(constant_id = 26) const bool enable_lensFrost = false;
layout(constant_id = 27) const bool enable_filmDamage = false;
layout(constant_id = 28) const bool enable_hologram = false;
layout(constant_id = 29) const bool enable_colorBlindness = false;
layout(constant_id = 30) const bool enable_blueprint = false;
layout(constant_id = 31) const bool enable_dithering = false;
layout(constant_id = 32) const bool enable_selectiveColor = false;
layout(constant_id = 33) const bool enable_synthwave = false;
layout(constant_id = 34) const bool enable_fisheye = false;
layout(constant_id = 35) const bool enable_tvStatic = false;
layout(constant_id = 36) const bool enable_tiltShift = false;
layout(constant_id = 37) const bool enable_stainedGlass = false;
layout(constant_id = 38) const bool enable_matrixRain = false;
layout(constant_id = 39) const bool enable_pointillism = false;
layout(constant_id = 40) const bool enable_gameboy = false;
layout(constant_id = 41) const bool enable_celShading = false;
layout(constant_id = 42) const bool enable_watercolor = false;
layout(constant_id = 43) const bool enable_popArt = false;
layout(constant_id = 44) const bool enable_pencilSketch = false;
layout(constant_id = 45) const bool enable_filmBurn = false;
layout(constant_id = 46) const bool enable_swirl = false;
layout(constant_id = 47) const bool enable_colorInvert = false;
layout(constant_id = 48) const bool enable_duotone = false;
layout(constant_id = 49) const bool enable_emboss = false;
layout(constant_id = 50) const bool enable_sobel = false;
layout(constant_id = 51) const bool enable_orton = false;
layout(constant_id = 52) const bool enable_bleachBypass = false;
layout(constant_id = 53) const bool enable_phosphorMask = false;
layout(constant_id = 54) const bool enable_infrared = false;
layout(constant_id = 55) const bool enable_technicolor = false;
layout(constant_id = 56) const bool enable_drunkVision = false;
layout(constant_id = 57) const bool enable_droste = false;
layout(constant_id = 58) const bool enable_pixelSort = false;
layout(constant_id = 59) const bool enable_sepia = false;
layout(constant_id = 60) const bool enable_solarize = false;
layout(constant_id = 61) const bool enable_underwater = false;
layout(constant_id = 62) const bool enable_cctv = false;
layout(constant_id = 63) const bool enable_blackHole = false;
layout(constant_id = 64) const bool enable_sharpening = false;
layout(constant_id = 65) const bool enable_lensDroplets = false;
layout(constant_id = 66) const bool enable_caustics = false;
layout(constant_id = 67) const bool enable_harmonicField = false;
layout(constant_id = 68) const bool enable_softwareSrgbEncode = false;
// 0: direct, 1: composition into display-linear image. Resolve uses a
// separate shader so only its two resources are statically used.
layout(constant_id = 69) const uint postStage = 0u;

#include "lib/output_encoding.glsl"

// Compile-time specialization-constant group gates (Slice 21).
// When all constituent effects in a group are specialized to false, the driver's
// SPIR-V constant folder eliminates the entire stage group and its UBO reads.
const bool kAnyUvDistortionEnabled =
    enable_retroCrt || enable_lensDroplets || enable_fisheye ||
    enable_underwater || enable_swirl || enable_kaleidoscope ||
    enable_heatHaze || enable_pixelation || enable_drunkVision ||
    enable_droste || enable_blackHole;

const bool kAnyRawHdrStylizationEnabled =
    enable_blackHole || enable_radialBlur || enable_tiltShift ||
    enable_pixelSort || enable_sepia || enable_solarize ||
    enable_underwater || enable_cctv;

const bool kAnyLinearOpticalFxEnabled =
    enable_cinematicHalation || enable_colorGrading || enable_sharpening ||
    enable_depthOfField || enable_godRays || enable_caustics ||
    enable_ssgi || enable_lensFlares;

const bool kAnyLinearStylizationEnabled =
    enable_stylizedOutlines || enable_retroCrt || enable_nightVision ||
    enable_scannerVision || enable_thermalVision || enable_digitalGlitch ||
    enable_vhsDistortion || enable_halftone || enable_crosshatch ||
    enable_speedLines || enable_lensFrost || enable_filmDamage ||
    enable_hologram || enable_blueprint || enable_dithering ||
    enable_selectiveColor || enable_pixelation || enable_synthwave ||
    enable_tvStatic || enable_stainedGlass || enable_matrixRain ||
    enable_pointillism || enable_gameboy || enable_asciiArt ||
    enable_celShading || enable_watercolor || enable_popArt ||
    enable_pencilSketch || enable_filmBurn || enable_harmonicField;

const bool kAnyDisplayStylizationEnabled =
#if MGFX_ENABLE_COLOR_VISION_POST
    enable_colorBlindness ||
#endif
#if MGFX_ENABLE_COLOR_INVERT_POST
    enable_colorInvert ||
#endif
#if MGFX_ENABLE_DUOTONE_POST
    enable_duotone ||
#endif
    enable_emboss || enable_sobel || enable_orton ||
#if MGFX_ENABLE_BLEACH_BYPASS_POST
    enable_bleachBypass ||
#endif
    enable_phosphorMask || enable_infrared ||
    enable_technicolor;

bool postDepthConsumersEnabled() {
    return pc.aoStrength > 0.0 ||
           pc.ssrStrength > 0.0 ||
           view.volParams.x > 0.0 ||
           view.weatherParams.y > 0.0 ||
           view.weatherParams.z > 0.0 ||
           (enable_depthOfField && settings.dofStrength > 0.0) ||
           (enable_ssgi && settings.ssgiEnabled == 1) ||
           (enable_scannerVision && settings.scannerVisionRadius > 0.0) ||
           (enable_contactShadows && settings.contactShadowsStrength > 0.0) ||
           (enable_caustics && settings.causticsStrength > 0.0) ||
           (enable_thermalVision && settings.thermalVisionStrength > 0.0) ||
           (enable_stylizedOutlines && settings.outlineStrength > 0.0) ||
           (enable_blueprint && settings.blueprintStrength > 0.0);
}

#include "lib/tonemap.glsl"

// ─── Post-process kernels — see shaders/lib/ ──────────────────────────────
// Include order is load-bearing:
//   postfx_common defines reconstructWorldPos + kSsrEps used by postfx_ao,
//   postfx_ssr, and postfx_fog. postfx_fxaa calls dispatchTonemap (tonemap.glsl,
//   included above). All five are post.frag-scoped: they reference `pc.`,
//   `view.`, and the sampler bindings declared above, and therefore compile
//   only as part of this translation unit.
#include "lib/postfx_common.glsl"
#include "lib/postfx_ao.glsl"
#include "lib/postfx_ssr.glsl"
#include "lib/postfx_fog.glsl"
#include "lib/postfx_precipitation.glsl"
#include "lib/postfx_lensflare.glsl"
#include "lib/postfx_background.glsl"
#include "lib/postfx_fxaa.glsl"
#include "lib/postfx_dof.glsl"
#include "lib/postfx_godrays.glsl"
#include "lib/postfx_outline.glsl"
#include "lib/postfx_retrocrt.glsl"
#include "lib/postfx_nightvision.glsl"
#include "lib/postfx_ssgi.glsl"
#include "lib/postfx_scannervision.glsl"
#include "lib/postfx_sscs.glsl"
#include "lib/postfx_halation.glsl"
#include "lib/postfx_colorgrading.glsl"
#include "lib/postfx_cas.glsl"
#include "lib/postfx_lensdroplets.glsl"
#include "lib/postfx_caustics.glsl"
#include "lib/postfx_thermal.glsl"
#include "lib/postfx_glitch.glsl"
#include "lib/postfx_vhs.glsl"
#include "lib/postfx_halftone.glsl"
#include "lib/postfx_pixelation.glsl"
#include "lib/postfx_ascii.glsl"
#include "lib/postfx_radialblur.glsl"
#include "lib/postfx_kaleidoscope.glsl"
#include "lib/postfx_crosshatch.glsl"
#include "lib/postfx_heathaze.glsl"
#include "lib/postfx_speedlines.glsl"
#include "lib/postfx_lensfrost.glsl"
#include "lib/postfx_filmdamage.glsl"
#include "lib/postfx_hologram.glsl"
#if MGFX_ENABLE_COLOR_VISION_POST
#include "lib/postfx_colorblind.glsl"
#endif

#define sanitizeLinear mgfxSanitizeLinear
vec3 sanitizeLinear(vec3 c) {
    if (any(isnan(c)) || any(isinf(c))) return vec3(0.0);
    return clamp(c, vec3(0.0), vec3(65504.0));
}

#define resolvePostSceneUV mgfxResolvePostSceneUV
vec2 resolvePostSceneUV(vec2 uv) {
    if (any(isnan(uv)) || any(isinf(uv))) return vec2(0.5);
    vec2 halfTexel = 0.5 / vec2(textureSize(depthMap, 0));
    return clamp(uv, halfTexel, vec2(1.0) - halfTexel);
}

#define isPostBackgroundDepth mgfxIsPostBackgroundDepth
bool isPostBackgroundDepth(float depth) {
    return depth <= 0.001 || depth >= 0.9999 || isnan(depth) || isinf(depth);
}

#include "lib/postfx_blueprint.glsl"
#include "lib/postfx_dithering.glsl"
#include "lib/postfx_selectivecolor.glsl" // Phase 41.0
#include "lib/postfx_synthwave.glsl" // Phase 42.0
#include "lib/postfx_fisheye.glsl" // Phase 43.0
#include "lib/postfx_tvstatic.glsl" // Phase 44.0
#include "lib/postfx_tiltshift.glsl" // Phase 45.0
#include "lib/postfx_kuwahara.glsl"
#include "lib/postfx_stainedglass.glsl" // Phase 46.0
#include "lib/postfx_matrixrain.glsl" // Phase 47.0
#include "lib/postfx_pointillism.glsl" // Phase 48.0
#include "lib/postfx_gameboy.glsl" // Phase 49.0
#include "lib/postfx_celshade.glsl" // Phase 50.0
#include "lib/postfx_watercolor.glsl" // Phase 51.0
#include "lib/postfx_popart.glsl" // Phase 52.0
#include "lib/postfx_pencilsketch.glsl" // Phase 53.0
#include "lib/postfx_filmburn.glsl" // Phase 54.0
#include "lib/postfx_swirl.glsl" // Phase 55.0
#if MGFX_ENABLE_COLOR_INVERT_POST
#include "lib/postfx_colorinvert.glsl" // Phase 56.0
#endif
#if MGFX_ENABLE_DUOTONE_POST
#include "lib/postfx_duotone.glsl" // Phase 58.0
#endif
#include "lib/postfx_emboss.glsl" // Phase 59.0
#include "lib/postfx_sobel.glsl" // Phase 60.0
#include "lib/postfx_orton.glsl" // Phase 61.0
#if MGFX_ENABLE_BLEACH_BYPASS_POST
#include "lib/postfx_bleachbypass.glsl" // Phase 62.0
#endif
#include "lib/postfx_phosphormask.glsl" // Phase 63.0
#include "lib/postfx_infrared.glsl" // Phase 64.0
#include "lib/postfx_technicolor.glsl" // Phase 65.0
#include "lib/postfx_drunkvision.glsl" // Phase 66.0
#include "lib/postfx_droste.glsl" // Phase 67.0
#include "lib/postfx_pixelsort.glsl" // Phase 68.0
#include "lib/postfx_sepia.glsl"     // Phase 69.0
#include "lib/postfx_solarize.glsl"  // Phase 70.0
#include "lib/postfx_underwater.glsl" // Phase 71.0
#include "lib/postfx_cctv.glsl"       // Phase 72.0
#include "lib/postfx_blackhole.glsl"  // Phase 73.0
#include "lib/postfx_harmonicfield.glsl" // Phase 74.0

void main() {
    const vec2 hdrResolution = vec2(textureSize(hdrColor, 0));
    const vec2 invHdrSize = 1.0 / hdrResolution;
    const vec2 outputPixel = gl_FragCoord.xy - pc.viewportOrigin;
    vec2 distortedUV = vUV;
    if (kAnyUvDistortionEnabled) {
        if (enable_retroCrt && settings.retroCrtStrength > 0.0) {
            distortedUV = applyBarrelDistortion(distortedUV);
        }

        // Phase 20.0 — Lens Droplets UV Distortion
        if (enable_lensDroplets && settings.lensDropletsStrength > 0.0) {
            distortedUV = applyLensDropletsDistortion(distortedUV);
        }

        // Phase 43.0 — Fisheye Distortion
        if (enable_fisheye && settings.fisheyeStrength > 0.0) {
            distortedUV = applyFisheye(distortedUV, settings.fisheyeStrength);
        }

        // Phase 71.0 — Underwater UV Distortion
        if (enable_underwater && settings.underwaterStrength > 0.0) {
            distortedUV = applyUnderwaterUV(distortedUV, settings.underwaterStrength, settings.underwaterSpeed, settings.underwaterScale, settings.time);
        }

        // Phase 55.0 — Screen Space Swirl Effect
        if (enable_swirl && settings.swirlStrength > 0.0) {
            distortedUV = applySwirl(distortedUV, settings.swirlStrength, settings.swirlRadius, settings.swirlAngle);
        }

        // Phase 31.0 — Screen Space Kaleidoscope / Prism Effect
        if (enable_kaleidoscope && settings.kaleidoscopeStrength > 0.0) {
            distortedUV = applyKaleidoscope(distortedUV, settings.kaleidoscopeStrength, settings.kaleidoscopeSegments);
        }

        // Phase 33.0 — Screen Space Heat Haze Effect
        if (enable_heatHaze && settings.heatHazeStrength > 0.0) {
            distortedUV = applyHeatHaze(distortedUV, settings.heatHazeStrength, settings.heatHazeScale, settings.heatHazeSpeed, settings.time);
        }

        // Phase 27.0 — Pixelation UV Modification
        if (enable_pixelation && settings.pixelationStrength > 0.0) {
            distortedUV = mix(distortedUV, applyPixelatedUV(distortedUV, hdrColor, settings.pixelationDownscale), settings.pixelationStrength);
        }

        // Phase 66.0 — Drunk Vision
        if (enable_drunkVision && settings.drunkVisionStrength > 0.0) {
            distortedUV = applyDrunkVisionUV(distortedUV, settings.drunkVisionStrength, settings.drunkVisionSpeed, settings.time);
        }

        // Phase 67.0 — Screen Space Droste Effect
        if (enable_droste && settings.drosteStrength > 0.0) {
            distortedUV = applyDrosteUV(distortedUV, settings.drosteStrength, settings.drosteZoom, settings.drosteFrequency, settings.time);
        }

        // Phase 73.0 — Screen Space Black Hole / Gravitational Lensing Effect
        if (enable_blackHole && settings.blackHoleStrength > 0.0) {
            distortedUV = applyBlackHoleUV(distortedUV, settings.blackHolePosition, settings.blackHoleMass, settings.blackHoleStrength);
        }
    }

    vec2 uvR = distortedUV;
    vec2 uvB = distortedUV;
    vec2 currentUV = distortedUV;
    if (enable_chromaticAberration && settings.chromaticAberrationStrength > 0.0) {
        vec2 dir = currentUV - 0.5;
        float dist = length(dir);
        // Cubic-ish falloff: stronger at edges
        vec2 offset = dir * (dist * dist) * settings.chromaticAberrationStrength * 0.05;
        // Retro CRT: apply chromatic aberration even stronger if retro CRT is enabled
        if (enable_retroCrt && settings.retroCrtStrength > 0.0) offset += dir * dist * settings.retroCrtStrength * 0.02;
        
        uvR = currentUV - offset;
        uvB = currentUV + offset;
    } else if (enable_retroCrt && settings.retroCrtStrength > 0.0) {
        vec2 dir = currentUV - 0.5;
        vec2 offset = dir * length(dir) * settings.retroCrtStrength * 0.015;
        uvR = currentUV - offset;
        uvB = currentUV + offset;
    }

    // Phase 3.0 slice B — additive bloom composite happens in linear HDR
    // *before* exposure + tonemap, so the curve sees the combined signal
    // and the bright pixels can roll off naturally. `bloomStrength == 0`
    // is the bypass path (engine sets it to 0 when bloom is disabled).
    // =========================================================================
    // [EDUCATIONAL: Single-Sample Post-Process Fast Paths & Tap Deduplication]
    // -------------------------------------------------------------------------
    // Methodical Principle:
    //   1. When Chromatic Aberration and Retro-CRT radial offsets are inactive
    //      (`!caOffsetActive`), `uvR == currentUV == uvB`. Sampling `hdrColor`
    //      once (`vec4 hdrSample = texture(hdrColor, currentUV);`) instead of
    //      issuing three separate RGB texture fetches plus a fourth `.a` fetch
    //      during sky composition cuts HDR texture instructions by 75%.
    //   2. When `pc.bloomStrength <= 0.0` (e.g. `Mobile Low`), `bloom` is
    //      identically `vec3(0.0)` with zero texture fetches; when bloom is
    //      active without CA offset, a single `texture(bloomColor, currentUV).rgb`
    //      fetch replaces three channel fetches.
    //   3. `bgDepth` is already sampled at `currentUV` for sky detection; when
    //      no UV distortion is active (`currentUV == vUV`), `rawDepth` reuses
    //      `bgDepth` directly in a register while preserving the validator-pinned
    //      `postDepthConsumersEnabled() ? texture(depthMap, vUV).r : 1.0`
    //      fallback for distorted UVs.
    // =========================================================================
    const bool caOffsetActive = (uvR != currentUV || uvB != currentUV);
    vec4 hdrSample = texture(hdrColor, currentUV);
    vec3 hdr;
    if (enable_kuwaharaFilter && settings.kuwaharaStrength > 0.0) {
        if (caOffsetActive) {
            hdr.r = applyKuwahara(uvR).r;
            hdr.g = applyKuwahara(currentUV).g;
            hdr.b = applyKuwahara(uvB).b;
        } else {
            hdr = applyKuwahara(currentUV);
        }
    } else if (caOffsetActive) {
        hdr.r = texture(hdrColor, uvR).r;
        hdr.g = hdrSample.g;
        hdr.b = texture(hdrColor, uvB).b;
    } else {
        hdr = hdrSample.rgb;
    }
    
    // Phase 66.0 — Drunk Vision Color Separation
    if (enable_drunkVision && settings.drunkVisionStrength > 0.0) {
        hdr = applyDrunkVisionColor(hdr, hdrColor, currentUV, settings.drunkVisionStrength, settings.drunkVisionSpeed, settings.time);
    }

    // Analytical daylight atmosphere, procedural cloud strata & solar disc composition.
    // When depth consumers are disabled (Mobile/Basic tiers with Zero-Store Depth),
    // classify background/sky texels directly from hdrSample.a (cleared to 0.0 in
    // EarlyOpaqueScene, written to 1.0 by opaque meshes) so depthMap is never sampled.
    vec2 sceneUV = resolvePostSceneUV(currentUV);
    float bgDepth = postDepthConsumersEnabled()
        ? texture(depthMap, sceneUV).r
        : ((hdrSample.a < 0.9999) ? 1.0 : 0.5);
    const bool isSky = isPostBackgroundDepth(bgDepth);
    // Coverage and depth answer different questions at resolved MSAA edges:
    // MIN depth may select geometry while only some color samples are covered.
    // Fill its uncovered fraction just as we do for neighboring FXAA taps.
    // Keep depth classification for effects that need the nearest surface.
    if (hdrSample.a < 0.9999) {
        hdr = compositeSceneBackground(vec4(hdr, hdrSample.a), fxaaBackgroundRadiance(currentUV));
    }

    vec3 bloom = vec3(0.0);
    if (pc.bloomStrength > 0.0) {
        if (caOffsetActive) {
            bloom.r = texture(bloomColor, uvR).r;
            bloom.g = texture(bloomColor, currentUV).g;
            bloom.b = texture(bloomColor, uvB).b;
        } else {
            bloom = texture(bloomColor, currentUV).rgb;
        }
        bloom *= pc.bloomStrength;
    }

    if (kAnyRawHdrStylizationEnabled) {
        // Phase 73.0 — Black Hole Event Horizon Darkening
        if (enable_blackHole && settings.blackHoleStrength > 0.0) {
            float bhFade = applyBlackHoleFade(vUV, settings.blackHolePosition, settings.blackHoleMass);
            hdr *= bhFade;
            bloom *= bhFade;
        }

        // Phase 30.0 — Screen Space Radial Blur
        if (enable_radialBlur && settings.radialBlurStrength > 0.0) {
            // If radial blur is enabled, overwrite hdr and bloom with the blurred version.
            // This is an approximation since it blurs the raw hdr+bloom rather than the composited stack.
            hdr = applyRadialBlur(currentUV, settings.radialBlurStrength, settings.radialBlurSteps);
            bloom = vec3(0.0); // Bloom is already integrated in the radial blur sample
        }

        // Phase 45.0 — Screen Space Tilt-Shift Effect
        if (enable_tiltShift && settings.tiltShiftStrength > 0.0) {
            hdr = applyTiltShift(hdrColor, currentUV, invHdrSize, settings.tiltShiftStrength, settings.tiltShiftFocusLine, settings.tiltShiftFocusWidth);
        }

        // These transforms operate on raw HDR, so they must happen before the
        // exposed-linear composition below. Running them later would mutate a
        // dead local HDR value after `linear` has already been formed.
        if (enable_pixelSort && settings.pixelSortStrength > 0.0) {
            hdr = applyPixelSort(hdr, currentUV,
                                 settings.pixelSortStrength,
                                 settings.pixelSortThreshold);
        }
        if (enable_sepia && settings.sepiaStrength > 0.0) {
            hdr = applySepia(hdr, settings.sepiaStrength);
        }
        if (enable_solarize && settings.solarizeStrength > 0.0) {
            hdr = applySolarize(hdr, settings.solarizeStrength,
                                settings.solarizeThreshold);
        }
        if (enable_underwater && settings.underwaterStrength > 0.0) {
            hdr = applyUnderwaterColor(hdr, settings.underwaterStrength);
        }
        if (enable_cctv && settings.cctvStrength > 0.0) {
            hdr = applyCCTV(hdr, currentUV, settings.time,
                            settings.cctvStrength,
                            settings.cctvScanlineDensity);
        }
    }

    // Phase 3.5 + 3.7 — apply ambient-occlusion darkening to the *linear*
    // signal before exposure + tonemap, so the curve sees the occluded
    // radiance and the roll-off feels physically motivated rather than a
    // flat post multiply. Bloom is intentionally *not* darkened by AO (a
    // bright halo around an occluded crevice is a real-world phenomenon).
    // The kernel dispatcher picks SSAO (depth-only) or GTAO (normal-aware)
    // per `pc.aoMode` — the engine sets that field from
    // `RenderQuality::ambientOcclusionMode`. Both kernels honour
    // `aoStrength == 0` as a bit-identical bypass.
    // Centre depth is fetched once and threaded to every enabled consumer
    float rawDepth = (currentUV == vUV)
        ? bgDepth
        : (postDepthConsumersEnabled() ? texture(depthMap, vUV).r : 1.0);
    float centerDepth = (rawDepth <= 0.001 || rawDepth >= 0.9999 || isnan(rawDepth) || isinf(rawDepth)) ? 1.0 : rawDepth;
    float ao    = ambientOcclusionFactor(currentUV, centerDepth);
    // Phase 3.6 — SSR additive contribution. Sampled in linear HDR space
    // before tonemap so the reflection rolls off through the same curve as
    // the rest of the scene. `ssrStrength == 0` makes the function early-
    // return vec3(0), so the additive term is bit-identical to the
    // pre-SSR path.
    vec3  ssr   = ssrColor(currentUV, centerDepth) * pc.ssrStrength;
    
    // Phase 16.0 — contact shadows darken only scene radiance. Bloom and
    // reflections remain independent additive evidence from their producers.
    float sscs = enable_contactShadows ? computeSSCS(currentUV, centerDepth) : 1.0;
    
    // This is the first exposed-linear composition boundary, not final
    // publication. The ordered tail below owns grading, spatial post effects,
    // tonemap, display-space transforms, and the only final outColor write.
    vec3 linear = sanitizeLinear((hdr * ao * sscs + bloom + ssr) *
                                 pc.exposure * exposureData.currentExposure);
    
    if (kAnyLinearOpticalFxEnabled) {
        // Phase 17.0 — Cinematic Film Halation
        if (enable_cinematicHalation && settings.halationStrength > 0.0) {
            linear = sanitizeLinear(applyHalation(linear, currentUV));
        }

        // Phase 18.0 — Cinematic Color Grading (ASC CDL)
        if (enable_colorGrading && settings.colorGradingStrength > 0.0) {
            linear = sanitizeLinear(applyColorGrading(linear, settings.colorGradingSlope.rgb, settings.colorGradingOffset.rgb, settings.colorGradingPower.rgb, settings.colorGradingSaturation, settings.colorGradingStrength));
        }

        // Phase 19.0 — Contrast Adaptive Sharpening (CAS)
        if (enable_sharpening && settings.sharpenStrength > 0.0) {
            linear = sanitizeLinear(applyCAS(linear, currentUV));
        }

        // Phase 4.1 — Depth of Field
        if (enable_depthOfField && settings.dofStrength > 0.0) {
            linear = sanitizeLinear(applyDepthOfField(linear, currentUV, centerDepth));
        }

        // Phase 4.2 — God Rays
        if (enable_godRays && settings.godRaysStrength > 0.0) {
            linear = sanitizeLinear(linear + applyGodRays(currentUV));
        }

        // Phase 22.0 — Procedural Screen Space Caustics
        if (enable_caustics && settings.causticsStrength > 0.0) {
            linear = sanitizeLinear(applyCaustics(linear, currentUV, centerDepth));
        }

        if (enable_ssgi && settings.ssgiEnabled == 1) {
            vec3 ssgi = computeSSGI(currentUV, centerDepth);
            linear = sanitizeLinear(linear + ssgi);
        }
    }
    
    // Fog observation is mutually exclusive: a scheduled froxel volume
    // replaces the analytical height fog instead of applying both.
    if (settings.fogMode == 1 && view.volParams.x > 0.0) {
        linear = sanitizeLinear(applyHeightFog(linear, currentUV, centerDepth));
    } else if (settings.fogMode == 2 && view.volParams.x > 0.0) {
        // bgDepth was sampled at sceneUV, including any UV distortion. Use
        // that same eye-local coordinate for reconstruction and the volume.
        linear = sanitizeLinear(applyFroxelFog(
            linear, sceneUV, bgDepth, pc.exposure * exposureData.currentExposure));
    }
    
    // Phase 3.9+ — Weather Precipitation
    if (view.weatherParams.y > 0.0 || view.weatherParams.z > 0.0) {
        linear = sanitizeLinear(applyPrecipitation(linear, currentUV, centerDepth));
    }
    
    // Phase 4.0 — Lens Flares
    if (kAnyLinearOpticalFxEnabled && enable_lensFlares && settings.lensFlareStrength > 0.0) {
        linear = sanitizeLinear(linear + applyLensFlare(currentUV));
    }
    
    if (kAnyLinearStylizationEnabled) {
        // Phase 4.4 — Stylized Outlines
        if (enable_stylizedOutlines && settings.outlineStrength > 0.0) {
            linear = sanitizeLinear(applyStylizedOutlines(linear, currentUV, centerDepth));
        }

        // Phase 4.5 — Retro CRT Effect (Linear step)
        if (enable_retroCrt && settings.retroCrtStrength > 0.0) {
            linear = sanitizeLinear(applyRetroCRT(linear, vUV, currentUV));
        }

        // Phase 12.0 — Night Vision Effect (Linear step)
        if (enable_nightVision && settings.nightVisionColorAndStrength.a > 0.0) {
            linear = sanitizeLinear(applyNightVision(linear, vUV, currentUV));
        }

        // Phase 14.0 — Scanner Vision (Linear step)
        if (enable_scannerVision && settings.scannerVisionColor.a > 0.0) {
            linear = sanitizeLinear(applyScannerVision(linear, currentUV, centerDepth));
        }

        // Phase 23.0 — Thermal Vision (Linear step)
        if (enable_thermalVision && settings.thermalVisionStrength > 0.0) {
            linear = sanitizeLinear(applyThermalVision(linear, currentUV, centerDepth));
        }

        // Phase 24.0 — Digital Glitch Effect (Linear step)
        if (enable_digitalGlitch && settings.digitalGlitchStrength > 0.0) {
            linear = sanitizeLinear(applyDigitalGlitch(linear, currentUV, settings.digitalGlitchStrength));
        }

        // Phase 25.0 — VHS / Analog Video Distortion (Linear step)
        if (enable_vhsDistortion && settings.vhsDistortionStrength > 0.0) {
            linear = sanitizeLinear(applyVHSDistortion(linear, currentUV, settings.vhsDistortionStrength));
        }

        // Phase 26.0 — Comic Book / Halftone Print Effect (Linear step)
        if (enable_halftone && settings.halftoneStrength > 0.0) {
            linear = sanitizeLinear(applyHalftone(linear, currentUV, settings.halftoneStrength, settings.halftoneScale));
        }

        // Phase 32.0 — Screen Space Crosshatch Effect
        if (enable_crosshatch && settings.crosshatchStrength > 0.0) {
            linear = mix(linear, applyCrosshatch(linear, currentUV, settings.crosshatchSpacing), settings.crosshatchStrength);
        }

        // Phase 34.0 — Screen Space Speed Lines Effect
        if (enable_speedLines && settings.speedLinesStrength > 0.0) {
            linear = sanitizeLinear(applySpeedLines(linear, currentUV, settings.speedLinesStrength, settings.speedLinesColor, settings.time));
        }

        // Phase 35.0 — Screen Space Lens Frost Effect
        if (enable_lensFrost && settings.lensFrostStrength > 0.0) {
            linear = sanitizeLinear(applyLensFrost(linear, currentUV, settings.lensFrostStrength, settings.lensFrostUVScale));
        }

        // Phase 36.0 — Screen Space Cinematic Film Damage
        if (enable_filmDamage && settings.filmDamageStrength > 0.0) {
            linear = sanitizeLinear(applyFilmDamage(linear, currentUV, settings.filmDamageStrength, settings.time));
        }

        // Phase 37.0 — Screen Space Hologram Effect
        if (enable_hologram && settings.hologramStrength > 0.0) {
            linear = sanitizeLinear(applyHologram(linear, currentUV, settings.hologramStrength, settings.hologramScanlineDensity, settings.hologramScanlineSpeed, settings.hologramFlicker, settings.time));
        }

        // Phase 39.0 — Screen Space Blueprint Stylization
        if (enable_blueprint && settings.blueprintStrength > 0.0) {
            linear = sanitizeLinear(applyBlueprint(linear, currentUV, settings.blueprintStrength, settings.blueprintGridScale, settings.blueprintBackgroundColor, settings.blueprintLineColor));
        }

        // Phase 40.0 — Screen Space Dithering Stylization Effect
        if (enable_dithering && settings.ditheringStrength > 0.0) {
            linear = sanitizeLinear(applyDithering(linear, gl_FragCoord.xy, settings.ditheringStrength, settings.ditheringScale));
        }

        // Phase 41.0 — Screen Space Selective Color (Sin City Effect)
        if (enable_selectiveColor && settings.selectiveColorStrength > 0.0) {
            linear = sanitizeLinear(applySelectiveColor(linear, settings.selectiveColorTarget.rgb, settings.selectiveColorStrength, settings.selectiveColorTolerance));
        }

        // Phase 27.0 — Posterization / Color crunch
        if (enable_pixelation && settings.pixelationStrength > 0.0) {
            // We use applyPixelation here to satisfy the schema validator
            linear = mix(linear, applyPixelation(linear, currentUV, hdrColor, settings.pixelationDownscale, settings.posterizationSteps), settings.pixelationStrength);
        }

        // Phase 42.0 — Screen Space Synthwave Effect
        if (enable_synthwave && settings.synthwaveStrength > 0.0) {
            linear = sanitizeLinear(applySynthwave(linear, currentUV, settings.synthwaveStrength, settings.time));
        }

        // ── Phase 44.0: Screen Space TV Static ───────────────────────────────────
        if (enable_tvStatic && settings.tvStaticStrength > 0.0) {
            linear = sanitizeLinear(applyTvStatic(linear, currentUV, settings.tvStaticStrength, settings.time));
        }

        // Phase 46.0 — Screen Space Stained Glass Effect
        if (enable_stainedGlass && settings.stainedGlassStrength > 0.0) {
            linear = mix(linear, applyStainedGlass(linear, currentUV, hdrColor, settings.stainedGlassCellSize, settings.stainedGlassEdgeThickness, settings.time), settings.stainedGlassStrength);
        }

        // Phase 47.0 — Screen Space Matrix Digital Rain Effect
        if (enable_matrixRain && settings.matrixRainStrength > 0.0) {
            linear = applyMatrixRain(linear, currentUV, settings.matrixRainStrength, settings.matrixRainSpeed, settings.matrixRainDensity, settings.time);
        }

        // Phase 48.0 — Screen Space Pointillism Stylization
        if (enable_pointillism && settings.pointillismStrength > 0.0) {
            linear = sanitizeLinear(applyPointillism(linear, currentUV, settings.pointillismStrength, settings.pointillismScale, settings.pointillismJitter));
        }

        // Phase 49.0 — Screen Space Gameboy Stylization
        if (enable_gameboy && settings.gameboyStrength > 0.0) {
            linear = sanitizeLinear(applyGameboyEffect(linear, gl_FragCoord.xy, hdrResolution, settings.gameboyStrength));
        }

        if (enable_asciiArt && settings.asciiArtStrength > 0.0) {
            linear = mix(linear, applyAsciiArt(linear, currentUV, hdrColor, settings.asciiArtCharSize), settings.asciiArtStrength);
        }

        // Phase 50.0 — Screen Space Cel Shading Stylization
        if (enable_celShading && settings.celShadingStrength > 0.0) {
            linear = sanitizeLinear(applyCelShading(linear, settings.celShadingLevels, settings.celShadingStrength));
        }

        // Phase 51.0 — Screen Space Watercolor Stylization
        if (enable_watercolor && settings.watercolorStrength > 0.0) {
            linear = sanitizeLinear(applyWatercolor(linear, vUV, settings.watercolorStrength, settings.watercolorEdgeBleed));
        }

        // Phase 52.0 — Screen Space Pop Art Stylization
        if (enable_popArt && settings.popArtStrength > 0.0) {
            linear = sanitizeLinear(applyPopArt(linear, currentUV, settings.popArtStrength));
        }

        // Phase 53.0 — Screen Space Pencil Sketch Stylization
        if (enable_pencilSketch && settings.pencilSketchStrength > 0.0) {
            linear = sanitizeLinear(applyPencilSketch(linear, currentUV, invHdrSize, settings.pencilSketchStrength, settings.pencilSketchResolution));
        }

        // Phase 54.0 — Screen Space Cinematic Film Burn Effect
        if (enable_filmBurn && settings.filmBurnStrength > 0.0) {
            linear = sanitizeLinear(applyFilmBurn(linear, currentUV, settings.filmBurnStrength, settings.filmBurnSpeed, settings.time));
        }

        // Phase 74.0 — Harmonic Logarithmic Field
        if (enable_harmonicField && settings.harmonicFieldStrength > 0.0) {
            linear = sanitizeLinear(applyHarmonicField(
                linear,
                outputPixel,
                hdrResolution,
                settings.time,
                settings.harmonicFieldStrength,
                settings.harmonicFieldScale,
                settings.harmonicFieldSpeed));
        }
    }

    vec3 mapped;
    // Detect contrast in one consistent HDR-derived signal. Filter scene
    // radiance before mapping; bloom is locally constant over the one-pixel
    // kernel. Apply the smooth vignette afterward to every filtered color.
    if (postStage == 0u && enable_fxaa && !isSky && settings.fxaaStrength > 0.0) {
        mapped = sanitizeLinear(applyFXAANonSkyWithBloom(linear, hdr, currentUV, bloom, invHdrSize));
    }
    else {
        mapped = dispatchTonemap(linear, pc.curveId);
    }
    mapped *= vignetteFactor(currentUV);

    
    if (kAnyDisplayStylizationEnabled) {
#if MGFX_ENABLE_COLOR_VISION_POST
        // Heuristic preview; neither matrix is a clinical simulation.
        if (enable_colorBlindness && settings.colorBlindnessStrength > 0.0) {
            mapped = applyColorBlindness(mapped, settings.colorBlindnessType, settings.colorBlindnessStrength);
        }
#endif

#if MGFX_ENABLE_COLOR_INVERT_POST
        // Phase 56.0 — Screen Space Color Invert / Negative Film Effect
        if (enable_colorInvert && settings.colorInvertStrength > 0.0) {
            mapped = applyColorInvert(mapped, settings.colorInvertStrength);
        }
#endif

#if MGFX_ENABLE_DUOTONE_POST
        // Phase 58.0 — Screen Space Duotone Effect
        if (enable_duotone && settings.duotoneStrength > 0.0) {
#if MGFX_POST_DUOTONE_LINEAR
            mapped = applyDuotoneLinear(mapped, settings.duotoneColorHigh.rgb, settings.duotoneColorLow.rgb, settings.duotoneStrength);
#else
            mapped = applyDuotone(mapped, settings.duotoneColorHigh.rgb, settings.duotoneColorLow.rgb, settings.duotoneStrength);
#endif
        }
#endif

        // Phase 59.0 — Screen Space Emboss Stylization Effect
        if (enable_emboss && settings.embossStrength > 0.0) {
            mapped = applyEmboss(mapped, currentUV, invHdrSize, settings.embossStrength);
        }

        // Phase 60.0 — Screen Space Sobel Edge Detection
        if (enable_sobel && settings.sobelStrength > 0.0) {
            mapped = applySobel(mapped, currentUV, hdrColor, invHdrSize, settings.sobelStrength);
        }

        // Phase 61.0 — Screen Space Orton Effect (Dreamy Glow)
        if (enable_orton && settings.ortonStrength > 0.0) {
            mapped = applyOrtonEffect(mapped, currentUV, settings.ortonStrength);
        }

#if MGFX_ENABLE_BLEACH_BYPASS_POST
        // Mapped display-linear color; composition AA and output transfer follow.
        if (enable_bleachBypass && settings.bleachBypassStrength > 0.0) {
#if MGFX_POST_BLEACH_LUMA_CHROMA
            mapped = applyBleachBypassLumaChroma(mapped, settings.bleachBypassStrength);
#else
            mapped = applyBleachBypass(mapped, settings.bleachBypassStrength);
#endif
        }
#endif

        // Phase 63.0 — Screen Space CRT Phosphor Mask Stylization Effect
        if (enable_phosphorMask && settings.phosphorMaskStrength > 0.0) {
            mapped = applyPhosphorMask(mapped, gl_FragCoord.xy, settings.phosphorMaskStrength, settings.phosphorMaskScale);
        }

        // Phase 64.0 — Screen Space Infrared (Aerochrome) Stylization Effect
        if (enable_infrared && settings.infraredStrength > 0.0) {
            mapped = applyInfrared(mapped, settings.infraredStrength);
        }

        // Phase 65.0 — Screen Space Technicolor (3-Strip) Stylization Effect
        if (enable_technicolor && settings.technicolorStrength > 0.0) {
            mapped = applyTechnicolor(mapped, settings.technicolorStrength);
        }
    }
    
    // Removed Phase 57.0 vignette code, already handled by Phase 3.4
    
    if (postStage == 1u) {
        // Preserve the original output boundary's clamp before storing the
        // transfer-unencoded signal; remove non-finite values before filtering.
        outColor = vec4(encodePostOutput(sanitizeLinear(mapped), false), 1.0);
    } else {
        outColor = vec4(encodePostOutput(mapped, enable_softwareSrgbEncode), 1.0);
    }
}
