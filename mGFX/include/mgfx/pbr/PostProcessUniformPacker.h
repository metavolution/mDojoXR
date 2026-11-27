// mgfx/pbr/PostProcessUniformPacker.h — pure, device-free post-process UBO and
// push-constant translation with bounded NaN/Inf sanitization.
//
// ============================================================================
// [EDUCATIONAL: Pure CPU->GPU Post-Process Uniform & Push-Constant Packing]
// ----------------------------------------------------------------------------
// Architectural Pattern:
//   Separating CPU->GPU uniform block assembly (`PostProcessPushConstantBlock`
//   and `PostProcessSettingsUBO`) from Vulkan resource/descriptor management
//   in `PostProcessPipeline.cpp` achieves three architectural properties:
//     1. Single-Path Shader Gating: Every optional post-processing effect is
//        controlled by a primary `*Strength` scalar that collapses to `0.0f`
//        whenever its corresponding `RenderQuality` flag is disabled, while
//        companion tuning parameters are sanitized into finite ranges.
//     2. Boundary Hygiene (NaN/Inf Immunity): Host or config-file mutations
//        cannot inject non-finite floats into `post.frag`'s std140 UBO or
//        push-constant block; every scalar and vector crosses `finiteOr` /
//        `finiteNonNegativeOr` before GPU upload.
//     3. Device-Free Unit Testability: Because these packers are pure functions
//        of `(RenderQuality, PostProcessConfig, float)`, contract tests can
//        verify bit-exact UBO/push-constant layouts without a Vulkan context.
// ============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include "mgfx/PostProcessConfig.h"
#include "mgfx/RenderQuality.h"
#include "mgfx/pbr/RenderSchema.h"

namespace mgfx::pbr {

[[nodiscard]] inline float finiteOr(float value, float fallback) noexcept {
    return std::isfinite(value) ? value : fallback;
}

[[nodiscard]] inline float finiteNonNegativeOr(float value, float fallback = 0.0f) noexcept {
    return (std::isfinite(value) && value >= 0.0f) ? value : fallback;
}

// Compensation scales manual exposure separately from auto-exposure metering.
// +1 EV doubles the scale; -1 EV halves it. Clamp finite stops to [-24, 24]
// and treat non-finite stops as zero. Saturate before conversion to float.
[[nodiscard]] inline float resolveExposureScale(float base, float compensationEV) noexcept {
    const float safeBase = finiteNonNegativeOr(base, 1.0f);
    const float stops = std::isfinite(compensationEV)
        ? std::clamp(compensationEV, -24.0f, 24.0f) : 0.0f;
    if (stops == 0.0f || safeBase == 0.0f) return safeBase;
    const double scaled = static_cast<double>(safeBase) * std::exp2(static_cast<double>(stops));
    const double maxFloat = static_cast<double>(std::numeric_limits<float>::max());
    return static_cast<float>(std::min(scaled, maxFloat));
}

[[nodiscard]] inline float gatedStrength(bool enabled, float value) noexcept {
    return enabled ? finiteNonNegativeOr(value, 0.0f) : 0.0f;
}

[[nodiscard]] inline math::vec2 finiteVec2Or(const math::vec2& v,
                                             const math::vec2& fallback) noexcept {
    return (std::isfinite(v.x) && std::isfinite(v.y)) ? v : fallback;
}

[[nodiscard]] inline math::vec3 finiteVec3Or(const math::vec3& v,
                                             const math::vec3& fallback) noexcept {
    return (std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)) ? v : fallback;
}

[[nodiscard]] inline math::vec4 finiteVec4Or(const math::vec4& v,
                                             const math::vec4& fallback) noexcept {
    return (std::isfinite(v.x) && std::isfinite(v.y) &&
            std::isfinite(v.z) && std::isfinite(v.w))
               ? v
               : fallback;
}

namespace detail {

template <typename Q>
[[nodiscard]] constexpr bool harmonicFieldEnabledFrom(const Q& q) noexcept {
    if constexpr (requires { q.harmonicFieldEnabled; }) {
        return static_cast<bool>(q.harmonicFieldEnabled);
    } else {
        return false;
    }
}

template <typename C>
[[nodiscard]] constexpr float harmonicFieldStrengthFrom(const C& c) noexcept {
    if constexpr (requires { c.harmonicFieldStrength; }) {
        return static_cast<float>(c.harmonicFieldStrength);
    } else {
        return 0.0f;
    }
}

template <typename C>
[[nodiscard]] constexpr float harmonicFieldScaleFrom(const C& c) noexcept {
    if constexpr (requires { c.harmonicFieldScale; }) {
        return static_cast<float>(c.harmonicFieldScale);
    } else {
        return 2.0f;
    }
}

template <typename C>
[[nodiscard]] constexpr float harmonicFieldSpeedFrom(const C& c) noexcept {
    if constexpr (requires { c.harmonicFieldSpeed; }) {
        return static_cast<float>(c.harmonicFieldSpeed);
    } else {
        return 0.35f;
    }
}

template <typename Q>
[[nodiscard]] constexpr std::int32_t fogModeFrom(const Q& q) noexcept {
    if constexpr (requires { q.fogMode; }) {
        return static_cast<std::int32_t>(q.fogMode);
    } else {
        return 0;
    }
}

}  // namespace detail

[[nodiscard]] inline PostProcessPushConstantBlock packPostProcessPushConstants(
    const RenderQuality& quality,
    const PostProcessConfig& runtime,
    float activeBloomStrength) noexcept {
    PostProcessPushConstantBlock ppc{};
    ppc.exposure         = resolveExposureScale(runtime.exposure, runtime.exposureCompensationEV);
    ppc.curveId          = static_cast<std::int32_t>(
        quality.tonemapEnabled ? runtime.tonemapCurve : TonemapCurve::Linear);
    ppc.bloomStrength    = finiteNonNegativeOr(activeBloomStrength, 0.0f);
    ppc.vignetteStrength = gatedStrength(quality.vignetteEnabled, runtime.vignetteStrength);
    ppc.vignetteInner    = finiteNonNegativeOr(runtime.vignetteInner, 0.55f);
    ppc.vignetteOuter    = finiteNonNegativeOr(runtime.vignetteOuter, 0.95f);
    ppc.aoStrength       = gatedStrength(quality.ambientOcclusionEnabled, runtime.aoStrength);
    ppc.aoRadius         = finiteNonNegativeOr(runtime.aoRadius, 1.0f);
    ppc.ssrStrength      = gatedStrength(
        quality.screenSpaceReflectionsEnabled, runtime.ssrStrength);
    ppc.ssrMaxRoughness  = finiteNonNegativeOr(runtime.ssrMaxRoughness, 0.60f);
    ppc.ssrThickness     = finiteNonNegativeOr(runtime.ssrThickness, 0.002f);
    ppc.ssrMaxStepsF     = static_cast<float>(runtime.ssrMaxSteps);
    ppc.ssrStepSize      = finiteNonNegativeOr(runtime.ssrStepSize, 0.25f);
    ppc.ssrFadeEdge      = finiteNonNegativeOr(runtime.ssrFadeEdge, 0.10f);
    ppc.aoMode           = (quality.ambientOcclusionMode == AmbientOcclusionMode::GTAO)
                               ? kAoModeGTAO
                               : kAoModeDepth;
    ppc.ssrRoughBlur     = finiteNonNegativeOr(runtime.ssrRoughnessBlur, 1.0f);
    ppc.viewportOrigin   = math::vec2(0.0f, 0.0f);
    return ppc;
}

[[nodiscard]] inline PostProcessSettingsUBO packPostProcessSettingsBlock(
    const RenderQuality& quality,
    const PostProcessConfig& runtime,
    float presentationSeconds) noexcept {
    PostProcessSettingsUBO ubo{};
    const float safeTime = finiteOr(presentationSeconds, 0.0f);

    // Core screen-space lighting, AA, and optical camera effects
    ubo.ssgiEnabled                 = quality.screenSpaceGlobalIlluminationEnabled ? 1 : 0;
    ubo.ssgiStrength                = gatedStrength(
        quality.screenSpaceGlobalIlluminationEnabled, runtime.ssgiStrength);
    ubo.ssgiRadius                  = finiteNonNegativeOr(runtime.ssgiRadius, 1.0f);
    ubo.ssgiMaxSteps                = static_cast<std::int32_t>(runtime.ssgiMaxSteps);
    ubo.fxaaStrength                = gatedStrength(quality.antialiasingFXAA, runtime.fxaaStrength);
    ubo.fxaaEdgeThreshold           = finiteNonNegativeOr(runtime.fxaaEdgeThreshold, 0.166f);
    ubo.fxaaEdgeThresholdMin        = finiteNonNegativeOr(runtime.fxaaEdgeThresholdMin, 0.0833f);
    ubo.fxaaSubpix                  = finiteNonNegativeOr(runtime.fxaaSubpix, 0.75f);
    ubo.chromaticAberrationStrength = gatedStrength(
        quality.chromaticAberrationEnabled, runtime.chromaticAberrationStrength);
    ubo.time                        = safeTime;
    ubo.lensFlareStrength           = gatedStrength(
        quality.lensFlaresEnabled, runtime.lensFlareStrength);
    ubo.lensFlareThreshold          = finiteNonNegativeOr(runtime.lensFlareThreshold, 1.5f);
    ubo.lensFlareGhosts             = runtime.lensFlareGhosts;
    ubo.lensFlareHaloWidth          = finiteNonNegativeOr(runtime.lensFlareHaloWidth, 0.25f);
    ubo.dofStrength                 = gatedStrength(
        quality.depthOfFieldEnabled, runtime.dofStrength);
    ubo.dofFocusDistance            = finiteNonNegativeOr(runtime.dofFocusDistance, 5.0f);
    ubo.dofFocusRange               = finiteNonNegativeOr(runtime.dofFocusRange, 2.0f);
    ubo.dofBlurRadius               = finiteNonNegativeOr(runtime.dofBlurRadius, 0.05f);
    ubo.godRaysStrength             = gatedStrength(quality.godRaysEnabled, runtime.godRaysStrength);

    // Stylized outlines, CRT, Kuwahara, Night Vision, and Scanner Vision
    ubo.outlineStrength        = gatedStrength(
        quality.stylizedOutlinesEnabled, runtime.outlineStrength);
    ubo.outlineThickness       = finiteNonNegativeOr(runtime.outlineThickness, 1.0f);
    ubo.outlineDepthThreshold  = finiteNonNegativeOr(runtime.outlineDepthThreshold, 1.0f);
    ubo.outlineNormalThreshold = finiteNonNegativeOr(runtime.outlineNormalThreshold, 0.5f);
    ubo.outlineColor           = finiteVec4Or(
        runtime.outlineColor, math::vec4(0.0f, 0.0f, 0.0f, 1.0f));
    ubo.retroCrtStrength       = gatedStrength(quality.retroCrtEnabled, runtime.retroCrtStrength);
    ubo.kuwaharaStrength       = quality.kuwaharaFilterEnabled ? 1.0f : 0.0f;
    ubo.kuwaharaRadius         = finiteNonNegativeOr(runtime.kuwaharaRadius, 4.0f);

    const math::vec3 nvgColor = finiteVec3Or(
        runtime.nightVisionColor, math::vec3(0.1f, 0.95f, 0.2f));
    const float nvgStrength   = gatedStrength(
        quality.nightVisionEnabled, runtime.nightVisionStrength);
    ubo.nightVisionColorAndStrength = math::vec4(
        nvgColor.x, nvgColor.y, nvgColor.z, nvgStrength);

    ubo.scannerVisionRadius    = quality.scannerVisionEnabled
                                     ? std::fmod( std::max(0.0f, safeTime) * 20.0f, 100.0f)
                                     : 0.0f;
    ubo.scannerVisionThickness = finiteNonNegativeOr(runtime.scannerVisionThickness, 0.05f);
    ubo.scannerVisionColor     = finiteVec4Or(
        runtime.scannerVisionColor, math::vec4(0.0f, 1.0f, 0.5f, 1.0f));

    // Contact shadows, film halation, ASC CDL color grading, and CAS sharpening
    ubo.contactShadowsStrength  = gatedStrength(
        quality.contactShadowsEnabled, runtime.contactShadowsStrength);
    ubo.contactShadowsRayLength = finiteNonNegativeOr(runtime.contactShadowsRayLength, 0.5f);
    ubo.contactShadowsMaxSteps  = runtime.contactShadowsMaxSteps;
    ubo.contactShadowsThickness = finiteNonNegativeOr(runtime.contactShadowsThickness, 0.05f);

    ubo.halationStrength  = gatedStrength(
        quality.cinematicHalationEnabled, runtime.halationStrength);
    ubo.halationThreshold = finiteNonNegativeOr(runtime.halationThreshold, 1.0f);
    ubo.halationRadius    = finiteNonNegativeOr(runtime.halationRadius, 2.0f);
    ubo.fogMode           = detail::fogModeFrom(quality);

    ubo.colorGradingStrength   = gatedStrength(
        quality.colorGradingEnabled, runtime.colorGradingStrength);
    ubo.colorGradingSlope      = finiteVec4Or(runtime.colorGradingSlope, math::vec4(1.0f));
    ubo.colorGradingOffset     = finiteVec4Or(runtime.colorGradingOffset, math::vec4(0.0f));
    ubo.colorGradingPower      = finiteVec4Or(runtime.colorGradingPower, math::vec4(1.0f));
    ubo.colorGradingSaturation = finiteNonNegativeOr(runtime.colorGradingSaturation, 1.0f);

    ubo.sharpenStrength      = gatedStrength(quality.sharpeningEnabled, runtime.sharpenStrength);
    ubo.lensDropletsStrength = gatedStrength(
        quality.lensDropletsEnabled, runtime.lensDropletsStrength);
    ubo.causticsStrength     = gatedStrength(quality.causticsEnabled, runtime.causticsStrength);
    ubo.causticsScale        = finiteNonNegativeOr(runtime.causticsScale, 0.5f);
    ubo.causticsSpeed        = finiteOr(runtime.causticsSpeed, 1.0f);

    // Thermal, glitch, halftone, pixelation, ASCII, radial blur, kaleidoscope, crosshatch
    ubo.thermalVisionStrength = gatedStrength(
        quality.thermalVisionEnabled, runtime.thermalVisionStrength);
    ubo.thermalVisionMinTemp  = finiteOr(runtime.thermalVisionMinTemp, 0.1f);
    ubo.thermalVisionMaxTemp  = finiteOr(runtime.thermalVisionMaxTemp, 0.9f);
    ubo.digitalGlitchStrength = gatedStrength(
        quality.digitalGlitchEnabled, runtime.digitalGlitchStrength);
    ubo.vhsDistortionStrength = gatedStrength(
        quality.vhsDistortionEnabled, runtime.vhsDistortionStrength);
    ubo.halftoneStrength      = gatedStrength(quality.halftoneEnabled, runtime.halftoneStrength);
    ubo.halftoneScale         = finiteNonNegativeOr(runtime.halftoneScale, 1.0f);

    ubo.pixelationStrength  = gatedStrength(quality.pixelationEnabled, runtime.pixelationStrength);
    ubo.pixelationDownscale = finiteNonNegativeOr(runtime.pixelationDownscale, 4.0f);
    ubo.posterizationSteps  = finiteNonNegativeOr(runtime.posterizationSteps, 8.0f);
    ubo.asciiArtStrength    = gatedStrength(quality.asciiArtEnabled, runtime.asciiArtStrength);
    ubo.asciiArtCharSize    = finiteNonNegativeOr(runtime.asciiArtCharSize, 8.0f);
    ubo.radialBlurStrength  = gatedStrength(quality.radialBlurEnabled, runtime.radialBlurStrength);
    ubo.radialBlurSteps     = runtime.radialBlurSteps;

    ubo.kaleidoscopeStrength = gatedStrength(
        quality.kaleidoscopeEnabled, runtime.kaleidoscopeStrength);
    ubo.kaleidoscopeSegments = finiteNonNegativeOr(runtime.kaleidoscopeSegments, 6.0f);
    ubo.crosshatchStrength   = gatedStrength(quality.crosshatchEnabled, runtime.crosshatchStrength);
    ubo.crosshatchSpacing    = finiteNonNegativeOr(runtime.crosshatchSpacing, 5.0f);

    // Heat haze, speed lines, lens frost, film damage, hologram, color blindness
    ubo.heatHazeStrength   = gatedStrength(quality.heatHazeEnabled, runtime.heatHazeStrength);
    ubo.heatHazeSpeed      = finiteOr(runtime.heatHazeSpeed, 1.0f);
    ubo.heatHazeScale      = finiteNonNegativeOr(runtime.heatHazeScale, 20.0f);
    ubo.speedLinesStrength = gatedStrength(quality.speedLinesEnabled, runtime.speedLinesStrength);
    ubo.speedLinesColor    = finiteVec4Or(runtime.speedLinesColor, math::vec4(1.0f));
    ubo.lensFrostStrength  = gatedStrength(quality.lensFrostEnabled, runtime.lensFrostStrength);
    ubo.lensFrostUVScale   = finiteNonNegativeOr(runtime.lensFrostUVScale, 5.0f);
    ubo.filmDamageStrength = gatedStrength(quality.filmDamageEnabled, runtime.filmDamageStrength);

    ubo.hologramStrength        = gatedStrength(quality.hologramEnabled, runtime.hologramStrength);
    ubo.hologramScanlineDensity = finiteNonNegativeOr(runtime.hologramScanlineDensity, 500.0f);
    ubo.hologramScanlineSpeed   = finiteOr(runtime.hologramScanlineSpeed, 5.0f);
    ubo.hologramFlicker         = finiteNonNegativeOr(runtime.hologramFlicker, 0.15f);

    const bool colorVisionActive = quality.colorBlindnessEnabled &&
        runtime.colorBlindnessType >= 1 && runtime.colorBlindnessType <= 3;
    ubo.colorBlindnessType     = colorVisionActive
                                     ? static_cast<std::int32_t>(runtime.colorBlindnessType)
                                     : 0;
    ubo.colorBlindnessStrength = gatedStrength(
        colorVisionActive, runtime.colorBlindnessStrength);

    // Blueprint, dithering, selective color, synthwave, fisheye, TV static, tilt-shift
    ubo.blueprintStrength        = gatedStrength(
        quality.blueprintEnabled, runtime.blueprintStrength);
    ubo.blueprintGridScale       = finiteNonNegativeOr(runtime.blueprintGridScale, 50.0f);
    ubo.blueprintBackgroundColor = finiteVec4Or(
        runtime.blueprintBackgroundColor, math::vec4(0.04f, 0.22f, 0.58f, 1.0f));
    ubo.blueprintLineColor       = finiteVec4Or(
        runtime.blueprintLineColor, math::vec4(1.0f, 1.0f, 1.0f, 1.0f));
    ubo.ditheringStrength        = gatedStrength(
        quality.ditheringEnabled, runtime.ditheringStrength);
    ubo.ditheringScale           = finiteNonNegativeOr(runtime.ditheringScale, 1.0f);

    ubo.selectiveColorTarget    = finiteVec4Or(
        runtime.selectiveColorTarget, math::vec4(1.0f, 0.0f, 0.0f, 1.0f));
    ubo.selectiveColorStrength  = gatedStrength(
        quality.selectiveColorEnabled, runtime.selectiveColorStrength);
    ubo.selectiveColorTolerance = finiteNonNegativeOr(runtime.selectiveColorTolerance, 0.1f);
    ubo.synthwaveStrength       = gatedStrength(quality.synthwaveEnabled, runtime.synthwaveStrength);
    ubo.fisheyeStrength         = gatedStrength(quality.fisheyeEnabled, runtime.fisheyeStrength);
    ubo.tvStaticStrength        = gatedStrength(quality.tvStaticEnabled, runtime.tvStaticStrength);
    ubo.tiltShiftStrength       = gatedStrength(quality.tiltShiftEnabled, runtime.tiltShiftStrength);
    ubo.tiltShiftFocusLine      = finiteOr(runtime.tiltShiftFocusLine, 0.5f);
    ubo.tiltShiftFocusWidth     = finiteNonNegativeOr(runtime.tiltShiftFocusWidth, 0.3f);

    // Stained glass, matrix rain, pointillism, gameboy, cel shading, watercolor, pop art, sketch
    ubo.stainedGlassStrength      = gatedStrength(
        quality.stainedGlassEnabled, runtime.stainedGlassStrength);
    ubo.stainedGlassCellSize      = finiteNonNegativeOr(runtime.stainedGlassCellSize, 0.05f);
    ubo.stainedGlassEdgeThickness = finiteNonNegativeOr(runtime.stainedGlassEdgeThickness, 0.01f);

    ubo.matrixRainStrength = gatedStrength(quality.matrixRainEnabled, runtime.matrixRainStrength);
    ubo.matrixRainSpeed    = finiteOr(runtime.matrixRainSpeed, 1.0f);
    ubo.matrixRainDensity  = finiteNonNegativeOr(runtime.matrixRainDensity, 10.0f);

    ubo.pointillismStrength = gatedStrength(
        quality.pointillismEnabled, runtime.pointillismStrength);
    ubo.pointillismScale    = finiteNonNegativeOr(runtime.pointillismScale, 40.0f);
    ubo.pointillismJitter   = finiteNonNegativeOr(runtime.pointillismJitter, 0.5f);

    ubo.gameboyStrength        = gatedStrength(quality.gameboyEnabled, runtime.gameboyStrength);
    ubo.celShadingStrength     = gatedStrength(
        quality.celShadingEnabled, runtime.celShadingStrength);
    ubo.celShadingLevels       = finiteNonNegativeOr(runtime.celShadingLevels, 4.0f);
    ubo.watercolorStrength     = gatedStrength(
        quality.watercolorEnabled, runtime.watercolorStrength);
    ubo.watercolorEdgeBleed    = finiteNonNegativeOr(runtime.watercolorEdgeBleed, 0.5f);
    ubo.popArtStrength         = gatedStrength(quality.popArtEnabled, runtime.popArtStrength);
    ubo.pencilSketchStrength   = gatedStrength(
        quality.pencilSketchEnabled, runtime.pencilSketchStrength);
    ubo.pencilSketchResolution = finiteNonNegativeOr(runtime.pencilSketchResolution, 1080.0f);

    // Film burn, swirl, color invert, duotone, emboss, sobel, orton, bleach, phosphor
    ubo.filmBurnStrength    = gatedStrength(quality.filmBurnEnabled, runtime.filmBurnStrength);
    ubo.filmBurnSpeed       = finiteOr(runtime.filmBurnSpeed, 1.0f);
    ubo.swirlStrength       = gatedStrength(quality.swirlEnabled, runtime.swirlStrength);
    ubo.swirlRadius         = finiteNonNegativeOr(runtime.swirlRadius, 0.5f);
    ubo.swirlAngle          = finiteOr(runtime.swirlAngle, 3.14159f);
    ubo.colorInvertStrength = gatedStrength(
        quality.colorInvertEnabled, runtime.colorInvertStrength);

    ubo.duotoneStrength  = gatedStrength(quality.duotoneEnabled, runtime.duotoneStrength);
    ubo.duotoneColorHigh = finiteVec4Or(
        runtime.duotoneColorHigh, math::vec4(1.0f, 0.5f, 0.0f, 1.0f));
    ubo.duotoneColorLow  = finiteVec4Or(
        runtime.duotoneColorLow, math::vec4(0.0f, 0.0f, 0.5f, 1.0f));

    ubo.embossStrength       = gatedStrength(quality.embossEnabled, runtime.embossStrength);
    ubo.sobelStrength        = gatedStrength(quality.sobelEnabled, runtime.sobelStrength);
    ubo.ortonStrength        = gatedStrength(quality.ortonEnabled, runtime.ortonStrength);
    ubo.bleachBypassStrength = gatedStrength(
        quality.bleachBypassEnabled, runtime.bleachBypassStrength);
    ubo.phosphorMaskStrength = gatedStrength(
        quality.phosphorMaskEnabled, runtime.phosphorMaskStrength);
    ubo.phosphorMaskScale    = finiteNonNegativeOr(runtime.phosphorMaskScale, 1.0f);

    // Infrared, technicolor, drunk vision, droste, pixel sort, sepia, solarize, underwater, CCTV, black hole
    ubo.infraredStrength    = gatedStrength(quality.infraredEnabled, runtime.infraredStrength);
    ubo.technicolorStrength = gatedStrength(
        quality.technicolorEnabled, runtime.technicolorStrength);
    ubo.drunkVisionStrength = gatedStrength(
        quality.drunkVisionEnabled, runtime.drunkVisionStrength);
    ubo.drunkVisionSpeed    = finiteOr(runtime.drunkVisionSpeed, 1.0f);
    ubo.drosteStrength      = gatedStrength(quality.drosteEnabled, runtime.drosteStrength);
    ubo.drosteZoom          = finiteNonNegativeOr(runtime.drosteZoom, 0.5f);
    ubo.drosteFrequency     = finiteNonNegativeOr(runtime.drosteFrequency, 3.0f);

    ubo.pixelSortStrength  = gatedStrength(quality.pixelSortEnabled, runtime.pixelSortStrength);
    ubo.pixelSortThreshold = finiteNonNegativeOr(runtime.pixelSortThreshold, 0.5f);
    ubo.sepiaStrength      = gatedStrength(quality.sepiaEnabled, runtime.sepiaStrength);
    ubo.solarizeStrength   = gatedStrength(quality.solarizeEnabled, runtime.solarizeStrength);
    ubo.solarizeThreshold  = finiteNonNegativeOr(runtime.solarizeThreshold, 0.5f);
    ubo.underwaterStrength = gatedStrength(quality.underwaterEnabled, runtime.underwaterStrength);
    ubo.underwaterSpeed    = finiteOr(runtime.underwaterSpeed, 1.0f);
    ubo.underwaterScale    = finiteNonNegativeOr(runtime.underwaterScale, 10.0f);

    ubo.cctvStrength        = gatedStrength(quality.cctvEnabled, runtime.cctvStrength);
    ubo.cctvScanlineDensity = finiteNonNegativeOr(runtime.cctvScanlineDensity, 100.0f);
    ubo.blackHoleStrength   = gatedStrength(quality.blackHoleEnabled, runtime.blackHoleStrength);
    ubo.blackHoleMass       = finiteNonNegativeOr(runtime.blackHoleMass, 1.0f);
    ubo.blackHolePosition   = finiteVec2Or(runtime.blackHolePosition, math::vec2(0.5f, 0.5f));
    ubo.harmonicFieldStrength = gatedStrength(
        detail::harmonicFieldEnabledFrom(quality),
        detail::harmonicFieldStrengthFrom(runtime));
    ubo.harmonicFieldScale    = finiteNonNegativeOr(
        detail::harmonicFieldScaleFrom(runtime), 2.0f);
    ubo.harmonicFieldSpeed    = finiteOr(
        detail::harmonicFieldSpeedFrom(runtime), 0.35f);
    ubo._pad_harmonicField    = 0.0f;

    return ubo;
}

// Bitmask classifying the 5 optional post-process stage families in post.frag.
// When `computePostProcessActiveGroupMask(ubo) == 0u`, the frame executes the
// pure 5-stage Core Aesthetic Fast Path (Sky -> AO/SSR/Fog -> Exposure/Bloom ->
// Tonemap -> Vignette/FXAA) with zero novelty or secondary stylization passes.
enum PostProcessActiveGroupBits : std::uint32_t {
    kPostGroupNone               = 0u,
    kPostGroupUvDistortion       = 1u << 0,
    kPostGroupRawHdrStylization  = 1u << 1,
    kPostGroupLinearOpticalFx    = 1u << 2,
    kPostGroupLinearStylization  = 1u << 3,
    kPostGroupDisplayStylization = 1u << 4,
};

[[nodiscard]] inline std::uint32_t computePostProcessActiveGroupMask(
    const PostProcessSettingsUBO& ubo) noexcept {
    std::uint32_t mask = kPostGroupNone;

    if (ubo.retroCrtStrength > 0.0f || ubo.lensDropletsStrength > 0.0f ||
        ubo.fisheyeStrength > 0.0f || ubo.underwaterStrength > 0.0f ||
        ubo.swirlStrength > 0.0f || ubo.kaleidoscopeStrength > 0.0f ||
        ubo.heatHazeStrength > 0.0f || ubo.pixelationStrength > 0.0f ||
        ubo.drunkVisionStrength > 0.0f || ubo.drosteStrength > 0.0f ||
        ubo.blackHoleStrength > 0.0f) {
        mask |= kPostGroupUvDistortion;
    }

    if (ubo.blackHoleStrength > 0.0f || ubo.radialBlurStrength > 0.0f ||
        ubo.tiltShiftStrength > 0.0f || ubo.pixelSortStrength > 0.0f ||
        ubo.sepiaStrength > 0.0f || ubo.solarizeStrength > 0.0f ||
        ubo.underwaterStrength > 0.0f || ubo.cctvStrength > 0.0f) {
        mask |= kPostGroupRawHdrStylization;
    }

    if (ubo.halationStrength > 0.0f || ubo.colorGradingStrength > 0.0f ||
        ubo.sharpenStrength > 0.0f || ubo.dofStrength > 0.0f ||
        ubo.godRaysStrength > 0.0f || ubo.causticsStrength > 0.0f ||
        (ubo.ssgiEnabled == 1 && ubo.ssgiStrength > 0.0f) ||
        ubo.lensFlareStrength > 0.0f) {
        mask |= kPostGroupLinearOpticalFx;
    }

    if (ubo.outlineStrength > 0.0f || ubo.retroCrtStrength > 0.0f ||
        ubo.nightVisionColorAndStrength.w > 0.0f || ubo.scannerVisionRadius > 0.0f ||
        ubo.thermalVisionStrength > 0.0f || ubo.digitalGlitchStrength > 0.0f ||
        ubo.vhsDistortionStrength > 0.0f || ubo.halftoneStrength > 0.0f ||
        ubo.crosshatchStrength > 0.0f || ubo.speedLinesStrength > 0.0f ||
        ubo.lensFrostStrength > 0.0f || ubo.filmDamageStrength > 0.0f ||
        ubo.hologramStrength > 0.0f || ubo.blueprintStrength > 0.0f ||
        ubo.ditheringStrength > 0.0f || ubo.selectiveColorStrength > 0.0f ||
        ubo.pixelationStrength > 0.0f || ubo.synthwaveStrength > 0.0f ||
        ubo.tvStaticStrength > 0.0f || ubo.stainedGlassStrength > 0.0f ||
        ubo.matrixRainStrength > 0.0f || ubo.pointillismStrength > 0.0f ||
        ubo.gameboyStrength > 0.0f || ubo.asciiArtStrength > 0.0f ||
        ubo.celShadingStrength > 0.0f || ubo.watercolorStrength > 0.0f ||
        ubo.popArtStrength > 0.0f || ubo.pencilSketchStrength > 0.0f ||
        ubo.filmBurnStrength > 0.0f || ubo.harmonicFieldStrength > 0.0f) {
        mask |= kPostGroupLinearStylization;
    }

    if (ubo.colorBlindnessStrength > 0.0f || ubo.colorInvertStrength > 0.0f ||
        ubo.duotoneStrength > 0.0f || ubo.embossStrength > 0.0f ||
        ubo.sobelStrength > 0.0f || ubo.ortonStrength > 0.0f ||
        ubo.bleachBypassStrength > 0.0f || ubo.phosphorMaskStrength > 0.0f ||
        ubo.infraredStrength > 0.0f || ubo.technicolorStrength > 0.0f) {
        mask |= kPostGroupDisplayStylization;
    }

    return mask;
}

}  // namespace mgfx::pbr
