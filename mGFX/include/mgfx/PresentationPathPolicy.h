#pragma once

// Frame graph shape resolution (construction-owned).
//
// A `DirectForward` request is admitted only when nothing in the enabled
// feature set consumes an offscreen HDR, depth, normal or velocity image after
// the scene pass, an operational direct graph is available, and both attachment
// formats support the accepted sample count. Otherwise the request falls back to the
// established `HdrComposite` graph as a whole, with `downgraded` recorded for
// provenance. There is never a partially direct renderer.
//
// Display-space post effects have no executing direct pass and must block
// admission rather than disappear. Capability defaults never imply support.
//
// docu/PLAN-QUEST3-ROOM01-PRESENTATION-PATH-FOVEATION-AND-DIRECT-FORWARD-2026-10-21.md §8

#include <cstdint>

#include "mgfx/PresentationAttachmentPolicy.h"
#include "mgfx/PresentationOutputLayout.h"
#include "mgfx/RenderQuality.h"
#include "mgfx/SceneOptionalPassPolicy.h"

namespace mgfx {

enum class DirectForwardBlocker : std::uint8_t {
    None = 0,
    Bloom,
    TemporalOrMotion,      // TAA / motion blur need history + velocity
    ScreenSpaceLighting,   // AO / SSR / SSGI / volumetric lighting / DOF
    SceneOptionalPass,     // VRS / contact shadows / clustered fog
    AttachmentPlan,        // normal G-buffer or opaque-scene capture (refraction)
    SampleCount,           // invalid or unsupported MSAA sample count
    PostEffect,
    GraphUnavailable,
    LightingStage,
    GenericCulling,
    ProceduralHistory,
    SceneScale,
    AutoExposure,
    ColorDomain,
    AttachmentSupport,
    OutputLayout,
};

[[nodiscard]] constexpr const char* directForwardBlockerName(DirectForwardBlocker b) noexcept {
    switch (b) {
        case DirectForwardBlocker::None:                return "none";
        case DirectForwardBlocker::Bloom:               return "bloom";
        case DirectForwardBlocker::TemporalOrMotion:    return "temporal-or-motion";
        case DirectForwardBlocker::ScreenSpaceLighting: return "screen-space-lighting";
        case DirectForwardBlocker::SceneOptionalPass:   return "scene-optional-pass";
        case DirectForwardBlocker::AttachmentPlan:      return "attachment-plan";
        case DirectForwardBlocker::SampleCount:         return "sample-count";
        case DirectForwardBlocker::PostEffect:          return "post-effect";
        case DirectForwardBlocker::GraphUnavailable:    return "graph-unavailable";
        case DirectForwardBlocker::LightingStage:       return "lighting-stage";
        case DirectForwardBlocker::GenericCulling:      return "generic-culling";
        case DirectForwardBlocker::ProceduralHistory:   return "procedural-history";
        case DirectForwardBlocker::SceneScale:          return "scene-scale";
        case DirectForwardBlocker::AutoExposure:        return "auto-exposure";
        case DirectForwardBlocker::ColorDomain:         return "color-domain";
        case DirectForwardBlocker::AttachmentSupport:   return "attachment-support";
        case DirectForwardBlocker::OutputLayout:        return "output-layout";
    }
    return "unknown";
}

struct PresentationPathPlan {
    PresentationPath path = PresentationPath::HdrComposite;
    // Actual scene raster sample count for the selected presentation path.
    std::uint32_t samples = 1u;
    // A DirectForward request fell back to HdrComposite.
    bool downgraded = false;
    DirectForwardBlocker blocker = DirectForwardBlocker::None;
    PresentationPath requestedPath = PresentationPath::HdrComposite;
    std::uint32_t requestedSamples = 1u;
    bool sampleCountReduced = false; // Supported 4x request explicitly reduced to 2x.
    bool fxaa = false; // Effective composite AA; false on admitted direct paths.
    bool taa = false;
    // Construction-owned composite raster topology; participates in drift checks.
    CompositeRenderMode compositeRenderMode = CompositeRenderMode::Uniform;

    [[nodiscard]] constexpr bool directForward() const noexcept {
        return path == PresentationPath::DirectForward;
    }
    friend constexpr bool operator==(const PresentationPathPlan&,
                                     const PresentationPathPlan&) = default;
};

// Copied construction facts, not a GPU name or optimistic planning mask.
// Frame-slot/eye resources and graph integration must exist before the owner
// sets directGraphAvailable. Unknown format/sample support remains zero.
struct PresentationPathSupport {
    std::uint32_t colorSampleMask = 0;
    std::uint32_t depthSampleMask = 0;
    bool directGraphAvailable = false;
    bool stage1Lighting = false;
    bool srgbColorAttachment = false;
    std::uint32_t genericCullingCapacity = 0;
    bool proceduralHistory = false;
    bool sceneOutputSameExtent = true;
    bool autoExposure = false;
    // Unknown/shared outputs cannot authorize whole-output direct eye scopes.
    PresentationOutputLayout outputLayout = PresentationOutputLayout::Unknown;
};

[[nodiscard]] constexpr bool isValidMsaaSampleCount(std::uint32_t samples) noexcept {
    return samples == 1u || samples == 2u || samples == 4u || samples == 8u;
}

// Feature-only blocker (no device capability). Exposed separately so app-level
// policy and tests can reason about admission without a Vulkan device.
[[nodiscard]] constexpr DirectForwardBlocker
resolveDirectForwardFeatureBlocker(const RenderQuality& quality) noexcept {
    // Unlike inline FXAA, this is a requested construction-owned post recipe.
    if (quality.composedImageFXAA) return DirectForwardBlocker::PostEffect;
    if (quality.bloomEnabled) return DirectForwardBlocker::Bloom;
    if (quality.antialiasingTAA || quality.motionBlurEnabled)
        return DirectForwardBlocker::TemporalOrMotion;
    if (quality.ambientOcclusionEnabled || quality.screenSpaceReflectionsEnabled ||
        quality.screenSpaceGlobalIlluminationEnabled ||
        quality.volumetricLightingEnabled || quality.depthOfFieldEnabled)
        return DirectForwardBlocker::ScreenSpaceLighting;
    const SceneOptionalPassPlan scene = resolveSceneOptionalPassPlan(quality);
    if (scene.variableRateShading || scene.contactShadows ||
        scene.clusteredVolumetricFog)
        return DirectForwardBlocker::SceneOptionalPass;
    const PresentationAttachmentPlan attachments =
        resolvePresentationAttachmentPlan(quality);
    if (attachments.normalGBuffer || attachments.opaqueSceneCapture)
        return DirectForwardBlocker::AttachmentPlan;
    if (quality.vignetteEnabled || quality.chromaticAberrationEnabled ||
        quality.lensFlaresEnabled || quality.godRaysEnabled ||
        quality.volumetricCloudsEnabled || quality.stylizedOutlinesEnabled ||
        quality.retroCrtEnabled || quality.kuwaharaFilterEnabled || quality.nightVisionEnabled ||
        quality.scannerVisionEnabled || quality.cinematicHalationEnabled ||
        quality.colorGradingEnabled || quality.sharpeningEnabled || quality.lensDropletsEnabled ||
        quality.causticsEnabled || quality.thermalVisionEnabled || quality.digitalGlitchEnabled ||
        quality.vhsDistortionEnabled || quality.halftoneEnabled || quality.pixelationEnabled ||
        quality.asciiArtEnabled || quality.radialBlurEnabled || quality.kaleidoscopeEnabled ||
        quality.crosshatchEnabled || quality.heatHazeEnabled || quality.speedLinesEnabled ||
        quality.lensFrostEnabled || quality.filmDamageEnabled || quality.hologramEnabled ||
        quality.colorBlindnessEnabled || quality.blueprintEnabled || quality.ditheringEnabled ||
        quality.selectiveColorEnabled || quality.synthwaveEnabled || quality.fisheyeEnabled ||
        quality.tvStaticEnabled || quality.tiltShiftEnabled || quality.stainedGlassEnabled ||
        quality.matrixRainEnabled || quality.pointillismEnabled || quality.gameboyEnabled ||
        quality.celShadingEnabled || quality.watercolorEnabled || quality.popArtEnabled ||
        quality.pencilSketchEnabled || quality.filmBurnEnabled || quality.swirlEnabled ||
        quality.colorInvertEnabled || quality.duotoneEnabled || quality.embossEnabled ||
        quality.sobelEnabled || quality.ortonEnabled || quality.bleachBypassEnabled ||
        quality.phosphorMaskEnabled || quality.infraredEnabled || quality.technicolorEnabled ||
        quality.drunkVisionEnabled || quality.drosteEnabled || quality.pixelSortEnabled ||
        quality.sepiaEnabled || quality.solarizeEnabled || quality.underwaterEnabled ||
        quality.cctvEnabled || quality.blackHoleEnabled)
        return DirectForwardBlocker::PostEffect;
    if (!isValidMsaaSampleCount(quality.directForwardSamples))
        return DirectForwardBlocker::SampleCount;
    return DirectForwardBlocker::None;
}

// AA flags describe composite fallback intent. Direct MSAA replaces FXAA only
// after admission. A missing 4x mode may select 2x; never silently fall to 1x.
[[nodiscard]] constexpr PresentationPathPlan
resolvePresentationPathPlan(const RenderQuality& quality,
                            const PresentationPathSupport& support = {}) noexcept {
    PresentationPathPlan plan;
    plan.compositeRenderMode = quality.compositeRenderMode;
    plan.requestedPath = quality.presentationPath;
    // This is also the selected count if a Direct request falls back.
    plan.samples = quality.compositeSamples;
    plan.requestedSamples = quality.presentationPath == PresentationPath::DirectForward
        ? quality.directForwardSamples : quality.compositeSamples;
    plan.fxaa = quality.antialiasingFXAA;
    plan.taa = quality.antialiasingTAA;
    if (quality.presentationPath != PresentationPath::DirectForward) {
        return plan;
    }
    DirectForwardBlocker blocker = resolveDirectForwardFeatureBlocker(quality);
    if (blocker == DirectForwardBlocker::None) {
        if (!support.directGraphAvailable) blocker = DirectForwardBlocker::GraphUnavailable;
        else if (!supportsDirectOutputLayout(support.outputLayout)) blocker = DirectForwardBlocker::OutputLayout;
        else if (!support.stage1Lighting) blocker = DirectForwardBlocker::LightingStage;
        else if (support.genericCullingCapacity != 0) blocker = DirectForwardBlocker::GenericCulling;
        else if (support.proceduralHistory) blocker = DirectForwardBlocker::ProceduralHistory;
        else if (!support.sceneOutputSameExtent) blocker = DirectForwardBlocker::SceneScale;
        else if (support.autoExposure) blocker = DirectForwardBlocker::AutoExposure;
        else if (!support.srgbColorAttachment) blocker = DirectForwardBlocker::ColorDomain;
        else if ((support.colorSampleMask & 1u) == 0u || (support.depthSampleMask & 1u) == 0u)
            blocker = DirectForwardBlocker::AttachmentSupport;
    }
    const std::uint32_t commonSamples = support.colorSampleMask & support.depthSampleMask;
    std::uint32_t samples = quality.directForwardSamples;
    if (blocker == DirectForwardBlocker::None && (commonSamples & samples) == 0u) {
        if (samples == 4u && (commonSamples & 2u) != 0u) samples = 2u;
        else blocker = DirectForwardBlocker::SampleCount;
    }
    if (blocker != DirectForwardBlocker::None) {
        plan.downgraded = true;
        plan.blocker = blocker;
        return plan;
    }
    plan.path = PresentationPath::DirectForward;
    plan.samples = samples;
    plan.sampleCountReduced = samples != quality.directForwardSamples;
    plan.fxaa = false;
    plan.taa = false;
    return plan;
}

}  // namespace mgfx
