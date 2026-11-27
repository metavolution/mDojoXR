// mgfx/FramePassAdmissionPolicy.h — pure per-frame optional-pass admission.
//
// [EDUCATIONAL NOTE: Consumer-Qualified Pass Admission]
// Construction policy says which GPU resources may exist. This pure policy
// decides which optional passes execute in *this* frame after draw demand and
// runtime readiness are known:
//   EffectivePass = RequestedOwnership ^ RuntimePipelineReady ^ FrameHasConsumer
// For example, a non-refractive alpha-blended mesh requires the translucent
// pass, but does NOT require copying the full-resolution opaque HDR target
// (`OpaqueSceneCopy`) unless at least one translucent draw actually refracts
// (`ior > 1.001 && transmissionFactor > 0.0`).
#pragma once

#include <cstdint>

namespace mgfx {

// The classifier and mesh recorder share this decision. An authored request
// can request capture, but cannot bypass generation/path admission; the cheap
// surface-only water mode always suppresses scene sampling.
[[nodiscard]] constexpr bool requiresOpaqueSceneSample(
        bool materialRefraction, bool explicitRefraction, bool surfaceOnly) noexcept {
    return !surfaceOnly && (materialRefraction || explicitRefraction);
}


// Planar radiance is consumed by scene-depth water in either its surface-only
// or refractive branch. This demand is independent of opaque-scene capture.
[[nodiscard]] constexpr bool requiresPlanarReflection(
        bool sceneDepthWater, bool authoredPlanar, bool fullRenderMode,
        bool materialRefraction, bool explicitRefraction, bool surfaceOnly) noexcept {
    return sceneDepthWater && authoredPlanar && fullRenderMode &&
        (surfaceOnly ? materialRefraction
                     : requiresOpaqueSceneSample(materialRefraction, explicitRefraction, false));
}


enum class FramePassFeatureReason : std::uint8_t {
    Admitted = 0,
    DisabledByOwnership = 1,
    NoFrameConsumer = 2,
    MissingRuntimeResource = 3,
};

struct FramePassAdmissionInput {
    bool cascadedShadowsOwned = false;
    bool shadowPipelinesAvailable = false;
    bool hasTranslucentDraws = false;
    bool translucentPipelinesAvailable = false;
    // True only when at least one translucent draw samples opaqueSceneMap
    // (KHR_materials_transmission > 0 with IOR > 1.001 or explicit flag).
    // Defaulted to true so legacy 6-field test initializers remain valid.
    bool hasRefractionConsumers = true;
    // Ready translucent pipelines alone do not prove an opaque-scene reader.
    bool refractionPipelinesAvailable = false;
    bool opaqueSceneCaptureOwned = false;
    bool refractionRuntimeResourcesAvailable = false;
    // Compatibility default for existing aggregate callers, as with refraction
    // demand above. Engine always supplies selected frame consumers explicitly.
    bool hasShadowConsumers = true;
};

struct EffectiveFrameFeatureSummary {
    FramePassFeatureReason shadows = FramePassFeatureReason::DisabledByOwnership;
    FramePassFeatureReason translucent = FramePassFeatureReason::NoFrameConsumer;
    FramePassFeatureReason refraction = FramePassFeatureReason::NoFrameConsumer;
};

struct FramePassAdmission {
    bool shadowsEnabled = false;
    bool translucentEnabled = false;
    bool refractionEnabled = false;
    EffectiveFrameFeatureSummary reasons{};
};

[[nodiscard]] constexpr FramePassAdmission resolveFramePassAdmission(
        const FramePassAdmissionInput& input) noexcept {
    const bool shadowsEnabled = input.cascadedShadowsOwned &&
                                input.shadowPipelinesAvailable &&
                                input.hasShadowConsumers;
    const FramePassFeatureReason shadowReason =
        !input.cascadedShadowsOwned ? FramePassFeatureReason::DisabledByOwnership
        : !input.hasShadowConsumers ? FramePassFeatureReason::NoFrameConsumer
        : !input.shadowPipelinesAvailable ? FramePassFeatureReason::MissingRuntimeResource
        : FramePassFeatureReason::Admitted;

    const bool translucentEnabled = input.hasTranslucentDraws &&
                                    input.translucentPipelinesAvailable;
    const FramePassFeatureReason translucentReason =
        !input.hasTranslucentDraws ? FramePassFeatureReason::NoFrameConsumer
        : !input.translucentPipelinesAvailable ? FramePassFeatureReason::MissingRuntimeResource
        : FramePassFeatureReason::Admitted;

    const bool refractionConsumersPresent =
        input.hasTranslucentDraws && input.hasRefractionConsumers;
    const bool refractionEnabled =
        translucentEnabled && input.hasRefractionConsumers &&
        input.refractionPipelinesAvailable &&
        input.opaqueSceneCaptureOwned &&
        input.refractionRuntimeResourcesAvailable;
    const FramePassFeatureReason refractionReason =
        !input.opaqueSceneCaptureOwned ? FramePassFeatureReason::DisabledByOwnership
        : !refractionConsumersPresent ? FramePassFeatureReason::NoFrameConsumer
        : (!translucentEnabled || !input.refractionPipelinesAvailable ||
           !input.refractionRuntimeResourcesAvailable)
            ? FramePassFeatureReason::MissingRuntimeResource
        : FramePassFeatureReason::Admitted;

    return {
        .shadowsEnabled = shadowsEnabled,
        .translucentEnabled = translucentEnabled,
        .refractionEnabled = refractionEnabled,
        .reasons = {
            .shadows = shadowReason,
            .translucent = translucentReason,
            .refraction = refractionReason,
        },
    };
}

}  // namespace mgfx
