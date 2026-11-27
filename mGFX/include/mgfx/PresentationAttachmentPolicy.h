#pragma once

// Attachments are construction-owned presentation resources.  Resolve their
// requirements once so allocation, scene writes, descriptor binding, and
// runtime-mutation validation cannot disagree about whether an image exists.

#include "mgfx/RenderQuality.h"
#include "mgfx/TemporalDepthHistory.h"

namespace mgfx {

struct PresentationAttachmentPlan {
    bool opaqueSceneCapture = false;
    bool normalGBuffer = false;
    bool velocityBuffer = false;
    // Narrow deformer-aware pilot: opt-in only via Engine::Config + TAA.
    bool temporalWindPilot = false;
    // Derived from the construction-owned mode, never an independent request.
    bool temporalDepthHistory = false;
    TemporalDepthHistoryMode temporalDepthHistoryMode = TemporalDepthHistoryMode::Disabled;
};

[[nodiscard]] constexpr PresentationAttachmentPlan
resolvePresentationAttachmentPlan(const RenderQuality& quality) noexcept {
    return {
        .opaqueSceneCapture = quality.refractionEnabled,
        .normalGBuffer = quality.screenSpaceReflectionsEnabled ||
                         quality.screenSpaceGlobalIlluminationEnabled ||
                         quality.scannerVisionEnabled ||
                         quality.antialiasingTAA ||
                         quality.variableRateShadingEnabled ||
                         (quality.ambientOcclusionEnabled &&
                          quality.ambientOcclusionMode == AmbientOcclusionMode::GTAO),
        // VRS samples motion independently of TAA; its explicit request must
        // retain the velocity attachment even with FXAA selected.
        .velocityBuffer = quality.antialiasingTAA || quality.variableRateShadingEnabled,
    };
}

}  // namespace mgfx
