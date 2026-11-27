#pragma once

// Cold value serialization shared by retired profiles and completed captures.
// Both callers supply their own recording-bound values; no live owner is read.
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>
#include "app/PresentationCaptureStamp.h"
#include "app/CapturedViewInputsJson.h"

namespace mdojo {

inline nlohmann::json recordedPresentationPlanJson(const mgfx::PresentationPathPlan& plan) {
    return {
        {"requestedPath", mgfx::presentationPathName(plan.requestedPath)},
        {"requestedSamples", plan.requestedSamples},
        {"effectivePath", mgfx::presentationPathName(plan.path)},
        {"samples", plan.samples}, {"downgraded", plan.downgraded},
        {"blocker", mgfx::directForwardBlockerName(plan.blocker)},
        {"sampleCountReduced", plan.sampleCountReduced},
        {"fxaa", plan.fxaa}, {"taa", plan.taa},
    };
}

inline nlohmann::json recordedRenderRecipeJson(const mgfx::vk::GpuTimingRenderRecipe& recipe) {
    return {{"presentation", recordedPresentationPlanJson(recipe.presentation)},
        {"sceneColorFormat", recipe.sceneColorFormat},
        {"sceneDepthFormat", recipe.sceneDepthFormat},
        {"outputColorFormat", recipe.outputColorFormat},
        {"bloomEnabled", recipe.bloomEnabled},
        {"autoExposureEnabled", recipe.autoExposureEnabled}};
}

inline nlohmann::json recordedImageFormationJson(const mgfx::vk::GpuImageFormation& image) {
    return {{"schema", "retired-image-formation-v1"},
        {"exposureScale", image.exposureScale}, {"tonemapCurve", image.tonemapCurve},
        {"outputDomain", image.domain == mgfx::vk::GpuImageDomain::DirectFragment
            ? "direct-fragment" : "quest-lean-composite"},
        {"ditherCodeAmplitude", image.ditherCodeAmplitude},
        {"autoExposureEnabled", image.autoExposureEnabled}};
}

inline nlohmann::json recordedSyntheticViewJson(const mgfx::vk::GpuSyntheticViewRecipe& view) {
    const auto& generator = view.generator;
    auto eyes = nlohmann::json::array();
    for (const auto& eye : view.eyes) {
        eyes.push_back({{"fovRadians", eye.fov}, {"nearM", eye.nearM},
            {"farM", eye.farM}, {"matrixColumnMajor", eye.matrix}});
    }
    nlohmann::json result = {{"schema", "retired-synthetic-view-v1"},
        {"projection", "vulkan-offcentre-y-flip-v1"},
        {"generator", {{"revision", generator.revision},
            {"fovRadians", generator.fov}, {"eyeOffsetsM", generator.eyeOffsetsM},
            {"headHeightM", generator.headHeightM},
            {"yawBoundariesSeconds", generator.yawBoundariesSeconds},
            {"yawRadians", generator.yawRadians}}}, {"eyes", std::move(eyes)}};
    if (generator.revision == 2) {
        result["generator"]["pitchRadians"] = generator.pitchRadians;
        result["generator"]["headOffsetM"] = generator.headOffsetM;
    }
    return result;
}

inline nlohmann::json room03aAnimationCaptureJson(
    const CapturePresentationSample& sample, const std::string& animationSha256) {
    return {{"schema", "mdojoxr.room03a.animationCapture.v1"},
        {"clock", "source-elapsed-render-f32-v1"},
        {"completedStep", sample.completedStep}, {"presentationTimeSeconds", sample.seconds},
        {"animationSha256", animationSha256}};
}

inline nlohmann::json room03mAnimationCaptureJson(
    const CapturePresentationSample& sample, const Room03mCaptureIdentity& identity) {
    return {{"schema", "mdojoxr.room03m.animationCapture.v1"},
        {"clock", "source-elapsed-render-f32-v1"},
        {"completedStep", sample.completedStep}, {"presentationTimeSeconds", sample.seconds},
        {"outputSha256", identity.outputSha256}, {"animationSha256", identity.animationSha256},
        {"codeFrameCount", identity.codeFrameCount}, {"framesPerSecond", identity.framesPerSecond},
        {"frameIndex", *identity.frameIndex}};
}

inline nlohmann::json room04x1AnimationCaptureJson(
    const CapturePresentationSample& sample, const Room04x1CaptureIdentity& identity) {
    return {{"schema", "mdojoxr.room04x1.animationCapture.v1"},
        {"clock", "source-elapsed-render-f32-v1"},
        {"completedStep", sample.completedStep}, {"presentationTimeSeconds", sample.seconds},
        {"outputSha256", identity.outputSha256}, {"animationSha256", identity.animationSha256},
        {"offsets", *identity.offsets}};
}

inline nlohmann::json room03bCaptureJson(
    const CapturePresentationSample& sample,const Room03BCaptureIdentity& identity,
    std::uint64_t qualityGeneration) {
    if(!sample.valid() || !identity.valid() || !identity.hasRenderedTime() || qualityGeneration==0)
        throw std::invalid_argument("invalid Room03B capture identity");
    return {{"schema","mdojoxr.room03b.capture.v1"},
        {"clock","renderer-monotonic-f64-wind-f32-v1"},
        {"completedStep",sample.completedStep},{"sourcePresentationTimeSeconds",sample.seconds},
        {"presentationTimeSeconds",*identity.presentationTimeSeconds},
        {"windUniformTimeSeconds",*identity.windUniformTimeSeconds},{"qualityGeneration",qualityGeneration},
        {"outputSha256",identity.outputSha256},{"effectiveUri",identity.effectiveUri}};
}

inline nlohmann::json room03b2CaptureJson(
    const CapturePresentationSample& sample, const Room03B2CaptureIdentity& identity,
    std::uint64_t qualityGeneration) {
    return {{"schema", "mdojoxr.room03b2.capture.v1"},
        {"clock", "renderer-monotonic-f64-wind-f32-v1"},
        {"completedStep", sample.completedStep}, {"presentationTimeSeconds", *identity.presentationTimeSeconds},
        {"windUniformTimeSeconds", *identity.windUniformTimeSeconds},
        {"qualityGeneration", qualityGeneration},
        {"outputSha256", identity.outputSha256}, {"effectiveUri", identity.effectiveUri}};
}





inline nlohmann::json capturedRenderInputsJson(const CapturedRenderInputs& inputs) {
    if(!inputs.valid())throw std::invalid_argument("invalid completed capture render inputs");
    const auto& workload = inputs.workload;
    nlohmann::json result;
    if(workload.views==1) {
        result={{"schema","captured-single-view-inputs-v1"},{"viewScope","single-view"},
            {"renderer",workload.renderer},{"views",1},
            {"sceneExtent",{{"width",workload.sceneWidth},{"height",workload.sceneHeight}}},
            {"outputExtent",{{"width",inputs.width},{"height",inputs.height}}},
            {"renderRecipe",recordedRenderRecipeJson(workload.renderRecipe)},
            {"imageFormation",workload.imageFormation.valid()?recordedImageFormationJson(workload.imageFormation):nlohmann::json(nullptr)},
            {"syntheticView",nullptr}};
    } else {
        result={{"schema", "captured-render-inputs-v1"}, {"eye", 0},
        {"renderer", workload.renderer}, {"views", workload.views},
        {"sceneExtent", {{"width", workload.sceneWidth}, {"height", workload.sceneHeight}}},
        {"outputExtent", {{"width", inputs.width}, {"height", inputs.height}}},
        {"renderRecipe", recordedRenderRecipeJson(workload.renderRecipe)},
        {"imageFormation", recordedImageFormationJson(workload.imageFormation)},
        {"syntheticView", recordedSyntheticViewJson(workload.syntheticView)}};
    }
    if(inputs.viewInputs.known)result["viewInputs"]=capturedViewInputsJson(inputs.viewInputs);
    return result;
}

} // namespace mdojo
