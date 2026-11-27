#pragma once

// Construction-owned render features allocate passes, descriptors, or images.
// Callers use explicit Engine methods for supported live transitions; they
// must not silently request a different construction-owned renderer after the
// engine has been initialized. This pure comparison keeps that boundary
// testable without needing a Vulkan device.

#include "mgfx/EnvironmentIblPolicy.h"
#include "mgfx/PresentationAttachmentPolicy.h"
#include "mgfx/PresentationPathPolicy.h"
#include "mgfx/PostProcessOwnership.h"
#include "mgfx/SceneOptionalPassPolicy.h"
#include "mgfx/ShadowOwnershipPolicy.h"

namespace mgfx {

struct RenderOwnershipDrift {
    bool taaPass = false;
    bool bloomPass = false;
    bool composedImageFXAA = false;
    bool duotoneRecipe = false;
    bool environmentIbl = false;
    bool variableRateShading = false;
    bool contactShadows = false;
    bool screenSpaceReflections = false;
    bool clusteredVolumetricFog = false;
    bool opaqueSceneCapture = false;
    bool normalGBuffer = false;
    bool velocityBuffer = false;
    bool cascadedShadows = false;
    bool shadowAtlas = false;
    // Frame graph shape (HdrComposite vs DirectForward, incl. MSAA samples).
    bool presentationPath = false;
    bool bleachBypassRecipe = false;
    bool colorVisionRecipe = false;
    bool colorInvertRecipe = false;

    [[nodiscard]] constexpr bool any() const noexcept {
        return taaPass || bloomPass || composedImageFXAA || duotoneRecipe || environmentIbl || variableRateShading ||
               contactShadows || screenSpaceReflections || clusteredVolumetricFog ||
               opaqueSceneCapture || normalGBuffer || velocityBuffer ||
               cascadedShadows || shadowAtlas || presentationPath || bleachBypassRecipe ||
               colorVisionRecipe || colorInvertRecipe;
    }
};

// Immutable construction facts needed to assess a prospective quality request.
// Keeping them together avoids a growing positional argument list and makes
// it explicit that requested quality is compared with resources already owned
// by the live renderer.
struct RenderOwnershipSnapshot {
    PostProcessOwnershipPlan    postProcess;
    SceneOptionalPassPlan       scene;
    EnvironmentIblPlan          environmentIbl;
    // The selected mesh variant is construction-owned. A stable safety
    // variant has no ambient sample path, so environment IBL is not an owned
    // resource concern until an explicit diagnostic/ambient variant is used.
    bool                         environmentIblConsumerEnabled = true;
    bool                         preparedStaticEnvironment = false;
    PresentationAttachmentPlan  attachments;
    ShadowOwnershipPlan         shadows;
    // Resolved graph shape and copied construction support. Prospective
    // requests must not regain optimistic capabilities during comparison.
    PresentationPathPlan        presentationPath;
    PresentationPathSupport     presentationSupport;
};

// `owned*` are the plans that constructed the live renderer. `requested` is
// the current mutable quality request. Motion blur is intentionally omitted:
// its policy permanently quarantines the pass, so a request cannot create a
// construction mismatch.
[[nodiscard]] constexpr RenderOwnershipDrift resolveRenderOwnershipDrift(
    const RenderQuality& requested,
    const RenderOwnershipSnapshot& owned) noexcept {
    const PostProcessOwnershipPlan requestedPostProcess =
        resolvePostProcessOwnership(requested);
    const SceneOptionalPassPlan requestedScene =
        resolveSceneOptionalPassPlan(requested);
    const EnvironmentIblPlan requestedEnvironmentIbl =
        resolveEnvironmentIblPlan(requested,
                                  owned.environmentIblConsumerEnabled,
                                  owned.preparedStaticEnvironment);
    const PresentationAttachmentPlan requestedAttachments =
        resolvePresentationAttachmentPlan(requested);
    const ShadowOwnershipPlan requestedShadows =
        resolveShadowOwnershipWithCapacity(requested, owned.shadows.shadowAtlasCapacity);
    const PresentationPathPlan requestedPath =
        resolvePresentationPathPlan(requested, owned.presentationSupport);

    return {
        .taaPass = owned.postProcess.taaPass != requestedPostProcess.taaPass,
        .bloomPass = owned.postProcess.bloomPass != requestedPostProcess.bloomPass,
        .composedImageFXAA =
            owned.postProcess.composedImageFXAA != requestedPostProcess.composedImageFXAA,
        .duotoneRecipe = owned.postProcess.duotone != requestedPostProcess.duotone ||
            owned.postProcess.duotoneImplementation != requestedPostProcess.duotoneImplementation,
        .environmentIbl =
            owned.environmentIbl.allocateRealCubes != requestedEnvironmentIbl.allocateRealCubes ||
            owned.environmentIbl.bootBake != requestedEnvironmentIbl.bootBake ||
            owned.environmentIbl.tickBake != requestedEnvironmentIbl.tickBake ||
            owned.environmentIbl.useBakedAmbient != requestedEnvironmentIbl.useBakedAmbient ||
            owned.environmentIbl.source != requestedEnvironmentIbl.source,
        .variableRateShading =
            owned.scene.variableRateShading != requestedScene.variableRateShading,
        .contactShadows =
            owned.scene.contactShadows != requestedScene.contactShadows ||
            (owned.scene.contactShadows && requestedScene.contactShadows &&
             owned.scene.contactShadowsResolutionDivisor !=
                 requestedScene.contactShadowsResolutionDivisor),
        .screenSpaceReflections =
            owned.postProcess.screenSpaceReflections != requestedPostProcess.screenSpaceReflections,
        .clusteredVolumetricFog =
            owned.scene.clusteredVolumetricFog != requestedScene.clusteredVolumetricFog,
        .opaqueSceneCapture =
            owned.attachments.opaqueSceneCapture != requestedAttachments.opaqueSceneCapture,
        .normalGBuffer =
            owned.attachments.normalGBuffer != requestedAttachments.normalGBuffer,
        .velocityBuffer =
            owned.attachments.velocityBuffer != requestedAttachments.velocityBuffer,
        .cascadedShadows =
            owned.shadows.cascadedShadows != requestedShadows.cascadedShadows,
        .shadowAtlas = owned.shadows.shadowAtlas != requestedShadows.shadowAtlas,
        .presentationPath =
            owned.presentationPath.path != requestedPath.path ||
            owned.presentationPath.samples != requestedPath.samples ||
            owned.presentationPath.compositeRenderMode != requestedPath.compositeRenderMode,
        .bleachBypassRecipe = owned.postProcess.bleachBypass != requestedPostProcess.bleachBypass ||
            (owned.postProcess.bleachBypass && requestedPostProcess.bleachBypass &&
             owned.postProcess.bleachBypassImplementation != requestedPostProcess.bleachBypassImplementation),
        .colorVisionRecipe = owned.postProcess.colorVision != requestedPostProcess.colorVision ||
            (owned.postProcess.colorVision && requestedPostProcess.colorVision &&
             owned.postProcess.colorVisionImplementation != requestedPostProcess.colorVisionImplementation),
        .colorInvertRecipe = owned.postProcess.colorInvert != requestedPostProcess.colorInvert ||
            (owned.postProcess.colorInvert && requestedPostProcess.colorInvert &&
             owned.postProcess.colorInvertImplementation != requestedPostProcess.colorInvertImplementation),
    };
}

// Compatibility convenience for callers that have not yet assembled a
// snapshot. New ownership boundaries should prefer the named aggregate above.
[[nodiscard]] constexpr RenderOwnershipDrift resolveRenderOwnershipDrift(
    const RenderQuality& requested,
    const PostProcessOwnershipPlan& ownedPostProcess,
    const SceneOptionalPassPlan& ownedScene,
    const EnvironmentIblPlan& ownedEnvironmentIbl,
    const PresentationAttachmentPlan& ownedAttachments,
    const ShadowOwnershipPlan& ownedShadows) noexcept {
    return resolveRenderOwnershipDrift(requested, RenderOwnershipSnapshot{
        .postProcess = ownedPostProcess,
        .scene = ownedScene,
        .environmentIbl = ownedEnvironmentIbl,
        .environmentIblConsumerEnabled = true,
        .preparedStaticEnvironment =
            ownedEnvironmentIbl.source == EnvironmentIblSource::PreparedStatic,
        .attachments = ownedAttachments,
        .shadows = ownedShadows,
        .presentationPath = {},
        .presentationSupport = {},
    });
}

}  // namespace mgfx
