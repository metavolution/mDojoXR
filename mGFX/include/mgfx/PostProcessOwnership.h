#pragma once

// Construction-time ownership policy for optional post-process resources.
// These choices allocate pipelines, descriptors, and extent-owned images, so
// they are fixed when PostProcessPipeline is created. Runtime auto-exposure is
// intentionally separate: its resident pass supports explicit toggling.

#include "mgfx/RenderQuality.h"

namespace mgfx {

struct PostProcessOwnershipPlan {
    bool taaPass = false;
    bool bloomPass = false;
    // Owns the composed-image intermediate and additional post pipelines.
    bool composedImageFXAA = false;
    // Enables the post-fragment reflection path; it owns no separate pass.
    bool screenSpaceReflections = false;
    // Duotone specializes the effect and selects its fragment implementation.
    bool duotone = false;
    DuotoneImplementation duotoneImplementation = DuotoneImplementation::ExperimentalSmoothstep;
    // Bleach bypass selects its own post fragment module.
    bool bleachBypass = false;
    BleachBypassImplementation bleachBypassImplementation = BleachBypassImplementation::ExperimentalOverlay;
    bool colorVision = false;
    ColorVisionImplementation colorVisionImplementation = ColorVisionImplementation::LinearRgbMatrix;
    bool colorInvert = false;
    ColorInvertImplementation colorInvertImplementation = ColorInvertImplementation::LinearRgb;
};

[[nodiscard]] constexpr PostProcessOwnershipPlan
resolvePostProcessOwnership(const RenderQuality& quality) noexcept {
    return {
        .taaPass = quality.antialiasingTAA,
        .bloomPass = quality.bloomEnabled,
        .composedImageFXAA = quality.composedImageFXAA,
        .screenSpaceReflections = quality.screenSpaceReflectionsEnabled,
        .duotone = quality.duotoneEnabled,
        .duotoneImplementation = quality.duotoneEnabled ? quality.duotoneImplementation
            : DuotoneImplementation::ExperimentalSmoothstep,
        .bleachBypass = quality.bleachBypassEnabled,
        .bleachBypassImplementation = quality.bleachBypassEnabled ? quality.bleachBypassImplementation
            : BleachBypassImplementation::ExperimentalOverlay,
        .colorVision = quality.colorBlindnessEnabled,
        .colorVisionImplementation = quality.colorBlindnessEnabled ? quality.colorVisionImplementation
            : ColorVisionImplementation::LinearRgbMatrix,
        .colorInvert = quality.colorInvertEnabled,
        .colorInvertImplementation = quality.colorInvertEnabled ? quality.colorInvertImplementation
            : ColorInvertImplementation::LinearRgb,
    };
}

}  // namespace mgfx
