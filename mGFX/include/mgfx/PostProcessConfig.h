#pragma once
#include "mgfx/math/Types.h"
#include "mgfx/pbr/Tonemap.h"
#include <vulkan/vulkan.h>
#include <cstdint>
#include <optional>

namespace mgfx {

struct PostProcessConfig {
    // Most fields in this value are scalar presentation tuning and may be
    // replaced at runtime through Engine::setPostProcessSettings(). The HDR
    // format defines image/pipeline ownership and belongs to the Engine
    // generation. Direct presentation also specializes tonemapCurve at Engine
    // construction; composite retains runtime curve selection. Exposure stays
    // runtime in either path. Auto exposure may only be enabled live if that
    // generation already owns its pass; otherwise reconstruction is required.
    pbr::TonemapCurve tonemapCurve = pbr::TonemapCurve::ACES;
    float             exposure     = 1.0f;
    VkFormat          hdrFormat    = VK_FORMAT_R16G16B16A16_SFLOAT; // construction-owned

    float         vignetteStrength = 0.40f;
    float         vignetteInner    = 0.55f;
    float         vignetteOuter    = 0.95f;
    
    float         retroCrtStrength = 0.5f;
    float         scannerVisionThickness = 0.05f;
    math::vec4    scannerVisionColor     = math::vec4(0.0f, 1.0f, 0.5f, 1.0f);

    float         aoStrength = 0.60f;
    float         aoRadius   = 1.0f;
    
    float         contactShadowsStrength = 1.0f;
    float         contactShadowsRayLength = 0.5f;
    std::int32_t  contactShadowsMaxSteps = 8;
    float         contactShadowsThickness = 0.05f;

    float         halationStrength  = 1.0f;
    float         halationThreshold = 1.0f;
    float         halationRadius    = 2.0f;

    float         ssrStrength     = 0.60f;
    float         ssrMaxRoughness = 0.60f;
    float         ssrThickness    = 0.002f;
    std::uint32_t ssrMaxSteps     = 32u;
    float         ssrStepSize     = 0.25f;
    float         ssrFadeEdge     = 0.10f;
    float         ssrRoughnessBlur = 1.0f;

    float         ssgiStrength = 0.50f;
    float         ssgiRadius   = 1.00f;
    std::uint32_t ssgiMaxSteps = 8u;

    // Atmospheric / volumetric haze dialled down: at strength 1.0 + inScatter
    // 0.6 the distance-graded fog washed the walls and background into a milky,
    // low-contrast veil (read as an over-exposed / HDR-blown look). Lighter
    // values keep atmospheric depth without flooding the scene.
    float         volumetricStrength        = 0.45f;
    float         volumetricHeightFalloff   = 0.05f;
    float         volumetricDistanceDensity = 0.02f;
    float         volumetricBaseHeight      = 0.0f;
    math::vec4    volumetricTint            = math::vec4(0.55f, 0.62f, 0.72f, 0.0f);
    float         volumetricInScatterStrength = 0.3f;
    float         volumetricPhaseG            = 0.7f;
    float         volumetricNoiseAmplitude    = 0.0f;

    float         refractionStrength  = 1.0f;
    float         refractionThickness = 0.05f;

    // Chromatic aberration keeps the authored rainbow fringing.
    float chromaticAberrationStrength = 1.0f;

    float lensFlareStrength  = 0.5f;
    float lensFlareThreshold = 1.5f;
    int   lensFlareGhosts    = 4;
    float lensFlareHaloWidth = 0.25f;
    
    float dofStrength      = 1.0f;
    float dofFocusDistance = 5.0f;
    float dofFocusRange    = 2.0f;
    float dofBlurRadius    = 0.05f;
    
    float godRaysStrength  = 0.5f;
    
    float outlineStrength        = 1.0f;
    float outlineThickness       = 1.0f;
    float outlineDepthThreshold  = 1.0f;
    float outlineNormalThreshold = 0.5f;
    math::vec4 outlineColor      = math::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    
    bool  autoExposureEnabled = true;
    float autoExposureMinLogLum = -10.0f;
    float autoExposureMaxLogLum = 2.0f;
    // Adaptation rate in inverse seconds. Negative values freeze adaptation;
    // non-finite values use 2.0. Zero preserves a valid current exposure.
    float autoExposureSpeed = 2.0f;
    
    float motionBlurStrength = 1.0f;
    float kuwaharaRadius = 4.0f;
    
    float nightVisionStrength = 1.0f;
    math::vec3 nightVisionColor = {0.1f, 0.95f, 0.2f};

    float         fxaaStrength         = 1.0f;
    float         fxaaEdgeThreshold    = 0.166f;
    float         fxaaEdgeThresholdMin = 0.0833f;
    float         fxaaSubpix           = 0.75f;
    
    // Phase 18.0 — ASC CDL Color Grading
    math::vec4    colorGradingSlope      = math::vec4(1.0f, 1.0f, 1.0f, 1.0f);
    math::vec4    colorGradingOffset     = math::vec4(0.0f, 0.0f, 0.0f, 0.0f);
    math::vec4    colorGradingPower      = math::vec4(1.0f, 1.0f, 1.0f, 1.0f);
    float         colorGradingSaturation = 1.0f;
    float         colorGradingStrength   = 1.0f;
    
    // Phase 19.0 — Contrast Adaptive Sharpening (CAS)
    float         sharpenStrength        = 0.5f;

    // Phase 20.0 — Screen Space Lens Droplets
    float         lensDropletsStrength   = 1.0f;

    // Phase 22.0 — Procedural Screen Space Caustics
    float         causticsStrength       = 1.0f;
    float         causticsScale          = 0.5f;
    float         causticsSpeed          = 1.0f;
    
    // Phase 23.0 — Thermal Vision
    float         thermalVisionStrength  = 1.0f;
    float         thermalVisionMinTemp   = 0.1f;
    float         thermalVisionMaxTemp   = 0.9f;

    // Phase 24.0 — Digital Glitch Effect
    float         digitalGlitchStrength  = 1.0f;

    // Phase 25.0 — VHS/Analog Video Distortion
    float         vhsDistortionStrength  = 1.0f;
    // Phase 26.0 — Comic Book Halftone
    float         halftoneStrength       = 1.0f;
    float         halftoneScale          = 1.0f;

    // Phase 27.0 — 8-bit Pixelation / Posterization Effect
    float         pixelationStrength     = 1.0f;
    float         pixelationDownscale    = 4.0f;
    float         posterizationSteps     = 8.0f;

    // Phase 28.0 — ASCII Art Post Process Effect
    float         asciiArtStrength       = 1.0f;
    float         asciiArtCharSize       = 8.0f;

    // Phase 30.0 — Screen Space Radial Blur
    float         radialBlurStrength     = 1.0f;
    std::int32_t  radialBlurSteps        = 8;
    
    // Phase 31.0 — Screen Space Kaleidoscope / Prism Effect
    float         kaleidoscopeStrength   = 1.0f;
    float         kaleidoscopeSegments   = 6.0f;

    // Phase 32.0 — Screen Space Crosshatch Effect
    float         crosshatchStrength     = 1.0f;
    float         crosshatchSpacing      = 5.0f;

    // Phase 33.0 — Screen Space Heat Haze Effect
    float         heatHazeStrength       = 1.0f;
    float         heatHazeSpeed          = 1.0f;
    float         heatHazeScale          = 20.0f;
    
    // Phase 34.0 — Screen Space Speed Lines
    float         speedLinesStrength     = 1.0f;
    math::vec4    speedLinesColor        = math::vec4(1.0f, 1.0f, 1.0f, 1.0f);

    // Phase 35.0 — Screen Space Lens Frost
    float         lensFrostStrength      = 1.0f;
    float         lensFrostUVScale       = 5.0f;

    // Phase 36.0 — Screen Space Cinematic Film Damage
    float         filmDamageStrength     = 1.0f;

    // Phase 37.0 — Screen Space Hologram Effect
    float         hologramStrength       = 1.0f;
    float         hologramScanlineDensity = 500.0f;
    float         hologramScanlineSpeed   = 5.0f;
    float         hologramFlicker         = 0.15f;

    // Optional heuristic color-vision preview. Matrix interpretation is selected
    // by RenderQuality::colorVisionImplementation; type and strength are runtime.
    int   colorBlindnessType        = 0;     // 0=None, 1=Protanopia, 2=Deuteranopia, 3=Tritanopia
    float colorBlindnessStrength    = 1.0f;

    // Phase 39.0 — Screen Space Blueprint Stylization
    float         blueprintStrength        = 1.0f;
    float         blueprintGridScale       = 50.0f;
    math::vec4    blueprintBackgroundColor = math::vec4(0.04f, 0.22f, 0.58f, 1.0f); // Classic blueprint blue
    math::vec4    blueprintLineColor       = math::vec4(1.0f, 1.0f, 1.0f, 1.0f);    // White lines

    // Phase 40.0 — Screen Space Dithering Stylization Effect
    float         ditheringStrength        = 1.0f;
    float         ditheringScale           = 1.0f;

    // Phase 41.0 — Screen Space Selective Color
    float         selectiveColorStrength   = 1.0f;
    float         selectiveColorTolerance  = 0.1f;
    float         synthwaveStrength        = 1.0f;
    math::vec4    selectiveColorTarget     = math::vec4(1.0f, 0.0f, 0.0f, 1.0f); // Default to isolating Red
    
    // Phase 43.0 — Screen Space Fisheye Effect
    float         fisheyeStrength          = 1.0f;
    
    // Phase 44.0 — Screen Space TV Static
    float         tvStaticStrength         = 1.0f;

    // Phase 45.0 — Screen Space Tilt-Shift Effect
    float         tiltShiftStrength        = 1.0f;
    float         tiltShiftFocusLine       = 0.5f;
    float         tiltShiftFocusWidth      = 0.3f;

    // Phase 46.0 — Screen Space Stained Glass Effect
    float         stainedGlassStrength       = 1.0f;
    float         stainedGlassCellSize       = 0.05f;
    float         stainedGlassEdgeThickness  = 0.01f;

    // Phase 47.0 — Screen Space Matrix Digital Rain Effect
    float         matrixRainStrength       = 1.0f;
    float         matrixRainSpeed          = 1.0f;
    float         matrixRainDensity        = 10.0f;

    // Phase 48.0 — Screen Space Pointillism Stylization
    float         pointillismStrength      = 1.0f;
    float         pointillismScale         = 40.0f;
    float         pointillismJitter        = 0.5f;

    // Phase 49.0 — Screen Space Gameboy Stylization Effect
    float         gameboyStrength          = 1.0f;

    // Phase 50.0 — Screen Space Cel Shading Stylization Effect
    float         celShadingStrength       = 1.0f;
    float         celShadingLevels         = 4.0f;
    // Phase 51.0 — Screen Space Watercolor Effect
    float         watercolorStrength       = 1.0f;
    float         watercolorEdgeBleed      = 0.5f;

    // Phase 52.0 — Screen Space Pop Art Effect
    float         popArtStrength           = 1.0f;

    // Phase 53.0 — Screen Space Pencil Sketch Stylization
    float         pencilSketchStrength     = 1.0f;
    float         pencilSketchResolution   = 1080.0f;

    // Phase 54.0 — Screen Space Cinematic Film Burn Effect
    float         filmBurnStrength         = 1.0f;
    float         filmBurnSpeed            = 1.0f;

    // Phase 55.0 — Screen Space Swirl Distortion Effect
    float         swirlStrength            = 1.0f;
    float         swirlRadius              = 0.5f;
    float         swirlAngle               = 3.14159f;

    // Phase 56.0 — Screen Space Color Invert / Negative Film Effect
    float         colorInvertStrength      = 1.0f;

    // Phase 57.0 — Screen Space Vignette Effect
    float         vignetteRadius           = 0.75f;

    // Phase 58.0 — Screen Space Duotone Effect
    math::vec4    duotoneColorHigh         = {1.0f, 0.5f, 0.0f, 1.0f}; // Default Orange
    math::vec4    duotoneColorLow          = {0.0f, 0.0f, 0.5f, 1.0f}; // Default Navy Blue
    float         duotoneStrength          = 1.0f;
    
    // Phase 59.0 — Screen Space Emboss Stylization Effect
    float         embossStrength           = 1.0f;
    
    // Phase 60.0 — Screen Space Sobel Edge Detection
    float         sobelStrength            = 1.0f;
    float         ortonStrength            = 0.5f;    // Phase 61.0 — Screen Space Dream / Soft Focus (Orton Effect)
    float         bleachBypassStrength     = 1.0f;    // Phase 62.0 — Screen Space Bleach Bypass Effect
    
    // Phase 63.0 — Screen Space CRT Phosphor Mask Stylization Effect
    float         phosphorMaskStrength     = 1.0f;
    float         phosphorMaskScale        = 1.0f;

    // Phase 64.0 — Screen Space Infrared (Aerochrome) Stylization Effect
    float         infraredStrength         = 1.0f;
    
    // Phase 65.0 — Screen Space Technicolor (3-Strip) Stylization Effect
    float         technicolorStrength      = 1.0f;

    // Phase 66.0 — Screen Space Drunk / Double Vision Stylization Effect
    float         drunkVisionStrength      = 1.0f;
    float         drunkVisionSpeed         = 1.0f;

    // Phase 67.0 — Screen Space Droste Effect
    float         drosteStrength         = 1.0f;
    float         drosteZoom             = 0.5f;
    float         drosteFrequency        = 3.0f;

    // ── Screen Space Pixel Sorting ──────────────────────────────────────────────────────────
    float         pixelSortStrength      = 1.0f;
    float         pixelSortThreshold     = 0.5f;

    // ── Screen Space Sepia ──────────────────────────────────────────────────────────────────
    float         sepiaStrength          = 1.0f;

    // ── Phase 70.0: Screen Space Solarize ───────────────────────────────────────────────────
    float         solarizeStrength       = 1.0f;
    float         solarizeThreshold      = 0.5f;

    // ── Phase 71.0: Screen Space Underwater Distortion ──────────────────────────────────────
    float         underwaterStrength     = 1.0f;
    float         underwaterSpeed        = 1.0f;
    float         underwaterScale        = 10.0f;

    // ── Phase 72.0: Screen Space CCTV / Security Camera ──────────────────────
    float         cctvStrength           = 1.0f;
    float         cctvScanlineDensity    = 100.0f;

    // ── Phase 73.0: Screen Space Gravitational Lensing (Black Hole) ──────────
    float         blackHoleStrength      = 1.0f;
    float         blackHoleMass          = 1.0f;
    math::vec2    blackHolePosition      = {0.5f, 0.5f};

    // ── Phase 74.0: Harmonic Logarithmic Field ─────────────────────────────────
    // Full-screen procedural field inspired by compact/tweet GLSL ray marchers.
    // Strength blends it over the existing HDR-linear scene; scale controls the
    // aspect-correct ray field of view and speed multiplies animation time.
    float         harmonicFieldStrength  = 1.0f;
    float         harmonicFieldScale     = 2.5f;
    float         harmonicFieldSpeed     = 1.0f;

    // Direct output noise, independent of the stylized composite dithering
    // effect. OFF is an explicit cost/quality diagnostic; keep one display
    // code as the default. A boolean prevents accidental oversized amplitudes.
    bool directDitherEnabled = true;

    // Rates are inverse seconds; brighten means increasing exposure gain,
    // darken means decreasing it. Omitted or non-finite overrides inherit the
    // sanitized common speed; finite negative overrides clamp to zero.
    std::optional<float> autoExposureBrightenSpeed;
    std::optional<float> autoExposureDarkenSpeed;

    // Finite positive normal target and active-adaptation gain bounds. Invalid pairs
    // fall back together to [0.01, 64]. Zero-rate and empty frames retain history.
    float autoExposureMinGain = 0.01f;
    float autoExposureMaxGain = 64.0f;

    // Manual exposure compensation in stops: +1 doubles and -1 halves the
    // manual exposure scale. Finite values clamp to [-24, 24]; non-finite
    // values use zero. This does not change auto-exposure metering/history.
    float exposureCompensationEV = 0.0f;

    // Scene-linear target used by auto-exposure metering, independent of EV
    // compensation. Invalid/non-positive values fall back to 0.18; finite
    // positive values clamp to [0.0001, 1] when packed for the GPU.
    float autoExposureTargetLuminance = 0.18f;

    [[nodiscard]] constexpr float directDitherCodeAmplitude() const noexcept {
        return directDitherEnabled ? 1.0f / 255.0f : 0.0f;
    }
};

inline bool validatePostProcessConfig(const PostProcessConfig& config) noexcept {
    (void)config;
    return true;
}

}
