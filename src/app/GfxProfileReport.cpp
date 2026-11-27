#include "app/GfxProfileReport.h"
#include "app/GfxRecordedInputsJson.h"
#include "app/XRDisplayRefreshJson.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <system_error>
#include <utility>
#include <nlohmann/json.hpp>

#include "persistence/SidecarFile.h"
#include "app/QuestAutomationIdentity.h"
#include "app/SceneWorkloadIdentityJson.h"
#include "app/Room01sVisualIdentityJson.h"
#include "render/Room01sPrototypeGeneration.h"

#ifdef __ANDROID__
#include <android/log.h>
#endif

namespace mdojo {

std::string makeGfxProfileReport(
    const GfxProfileWindow& window, const GfxProfileMetadata& metadata,
    const GfxProfileSeries* series) {
    using Json = nlohmann::json;
    const auto& id = window.identity();
    const auto& stats = window.durations();
    Json metrics = nullptr;
    if (stats.frames() != 0) {
        metrics = {{"averageMs", stats.averageMs()}, {"p50Ms", stats.percentileMs(50)},
                   {"p95Ms", stats.percentileMs(95)}, {"p99Ms", stats.percentileMs(99)},
                   {"maxMs", stats.maxMs()}};
        if (window.bloomSamples() > 0) metrics["bloomMs"] = window.averageBloomMs();
        if (window.stageSamples() > 0) {
            if (id.workload.renderRecipe.direct()) {
                metrics["stagesMs"] = {
                    {"shadowsAndGlobal", window.averageStageMs(mgfx::vk::GpuStageMarker::ShadowsAndGlobalEnd)},
                    {"sceneAndHudResolve", window.averageStageMs(mgfx::vk::GpuStageMarker::SceneAndViewPostEnd)},
                    {"transportTransitions", window.averageStageMs(mgfx::vk::GpuStageMarker::CompositionAndHudEnd)},
                };
            } else metrics["stagesMs"] = {
                {"shadowsAndGlobal", window.averageStageMs(mgfx::vk::GpuStageMarker::ShadowsAndGlobalEnd)},
                {"sceneAndViewPost", window.averageStageMs(mgfx::vk::GpuStageMarker::SceneAndViewPostEnd)},
                {"exposure", id.workload.renderRecipe.known &&
                    !id.workload.renderRecipe.autoExposureEnabled ? Json(nullptr) :
                    Json(window.averageStageMs(mgfx::vk::GpuStageMarker::ExposureEnd))},
                {"compositionAndHud", window.averageStageMs(mgfx::vk::GpuStageMarker::CompositionAndHudEnd)},
            };
        }
    }
    Json xrEyes = Json::array();
    for (std::uint32_t i = 0; i < metadata.xrViewCount && i < metadata.xrEyes.size(); ++i) {
        const auto& eye = metadata.xrEyes[i];
        xrEyes.push_back({{"recommendedWidth", eye.recommendedWidth},
                          {"recommendedHeight", eye.recommendedHeight},
                          {"width", eye.width}, {"height", eye.height}});
    }
    Json presentationPlan = nullptr;
    if (metadata.presentationPlan) presentationPlan = recordedPresentationPlanJson(*metadata.presentationPlan);
    Json renderRecipe = nullptr;
    const auto& recipe = id.workload.renderRecipe;
    if (window.lastSubmission() != 0 && recipe.known) {
        if (metadata.presentationPlan && *metadata.presentationPlan != recipe.presentation)
            throw std::runtime_error("profile metadata conflicts with retired presentation recipe");
        presentationPlan = recordedPresentationPlanJson(recipe.presentation);
        renderRecipe = recordedRenderRecipeJson(recipe);
    }
    const char* workloadControl = "existing-session-no-scripted-route";
    if (metadata.platform == "quest-openxr-synthetic-render-test") {
        workloadControl = "scripted-basic-v1-fixed-72hz-input";
    } else if (!metadata.desktopWorkloadControl.empty()) {
        workloadControl = metadata.desktopWorkloadControl.c_str();
    }
    Json report{
        {"schema", "mdojoxr.gfx-profile.v1"}, {"protocol", "room01-gpu-180-900"},
        {"status", gfxProfileStatusName(window.status())}, {"reason", window.reason()},
        {"facility", mgfx::vk::gpuTimingStatusName(window.facility())},
        {"scope", "retired-renderer-command-interval"},
        {"workloadControl", workloadControl},
        {"histogramBucketMs", FrameStats::kBucketMs},
        {"warmupTarget", GfxProfileWindow::kWarmup}, {"warmupObserved", window.warmed()},
        {"measurementTarget", GfxProfileWindow::kMeasurement},
        {"measurementObserved", window.measured()}, {"available", stats.frames()},
        {"stageSamples", window.stageSamples()},
        {"renderRecipeSchema", "accepted-render-recipe-v1"},
        {"stageLayout", mgfx::vk::gpuStageLayoutName(recipe)},
        {"renderCoverageSchema", "complete-view-family-v1"},
        {"renderedSamples", window.warmed() + window.measured()},
        {"bloomScopeSchema", "per-view-bloom-v1"},
        {"bloomSamples", window.bloomSamples()},
        {"unavailable", window.unavailable()}, {"metrics", metrics},
        {"firstMeasuredSubmission", window.firstMeasuredSubmission()},
        {"lastObservedSubmission", window.lastSubmission()},
        {"identity", window.lastSubmission() == 0 ? Json(nullptr) : Json{{"deviceGeneration", window.device()},
            {"renderer", id.workload.renderer}, {"presentation", id.presentation},
            {"qualityTier", id.workload.qualityTier}, {"views", id.workload.views},
            {"renderRecipe", renderRecipe},
            {"width", id.width}, {"height", id.height},
            {"sceneExtent", id.workload.sceneWidth == 0 || id.workload.sceneHeight == 0
                ? Json(nullptr) : Json{{"width", id.workload.sceneWidth},
                                       {"height", id.workload.sceneHeight}}}}},
        {"metadata", {{"platform", metadata.platform}, {"gpu", metadata.gpu},
            {"vendorId", metadata.vendorId}, {"deviceId", metadata.deviceId},
            {"driverVersion", metadata.driverVersion}, {"apiVersion", metadata.apiVersion},
            {"graphicsProfile", metadata.graphicsProfile},
            {"graphicsDetail", metadata.graphicsDetail},
            {"qualityGeneration", metadata.qualityGeneration},
            {"stylePublicationSha256", metadata.styleSha256},
            {"verifiedStyleTextureBytes", metadata.verifiedTextureBytes},
            {"roomState", metadata.roomState}, {"saberState", metadata.saberState},
            {"roomPathFingerprint", metadata.roomPathFingerprint},
            {"desktopPresentMode", metadata.desktopPresentMode == UINT32_MAX
                ? Json(nullptr) : Json(metadata.desktopPresentMode)},
            {"cpuTimingEnabled", metadata.cpuTimingEnabled},
            {"presentationPlan", presentationPlan},
            {"xrPresentation", metadata.xrViewCount == 0 ? Json(nullptr) : Json{
                {"extentMode", metadata.xrFixedEyeExtent ? "fixed" : "recommended-scale"},
                {"requestedExtent", metadata.xrFixedEyeExtent ? Json{
                    {"width", metadata.xrFixedEyeExtent->width},
                    {"height", metadata.xrFixedEyeExtent->height}} : Json(nullptr)},
                {"requestedLinearScale", metadata.xrFixedEyeExtent
                    ? Json(nullptr) : Json(metadata.xrEyeRenderScale)},
                {"viewCount", metadata.xrViewCount}, {"eyes", xrEyes}}}}},
        {"limits", "GPU dependencies included; no compositor/display/thermal metrics; "
                   "no final query drain; bind binary/content/workload externally"},
    };
    if (metadata.xrDisplayRefresh) {
        report["metadata"]["xrDisplayRefresh"] = xrDisplayRefreshJson(*metadata.xrDisplayRefresh);
        report["limits"] = "GPU dependencies included; refresh is a point observation, not a sustained-rate measurement; "
            "no compositor pacing or thermal metrics; no final query drain; bind binary/content/workload externally";
    }
    if (window.measured() > 0) {
        const auto& selections = window.passSelections();
        report["framePassSelections"] = {
            {"schema", "frame-pass-selection-v1"},
            {"scope", "measured-retired-frame-selections"},
            {"knownSamples", selections.knownSamples},
            {"unknownSamples", window.measured() - selections.knownSamples},
            {"shadowCasterSamples", selections.shadowCasterSamples},
            {"shadowRasterSamples", selections.shadowRasterSamples},
            {"shadowLayoutOnlySamples", selections.shadowLayoutOnlySamples},
            {"translucentSamples", selections.translucentSamples},
            {"genericCullingSamples", selections.genericCullingSamples},
        };
    }
    const auto& guide = window.guideRecordings();
    if (guide.knownSamples > 0) {
        Json views = Json::array();
        for (std::uint32_t view = 0; view < id.workload.views &&
             view < guide.recordedViewSamples.size(); ++view)
            views.push_back(guide.recordedViewSamples[view]);
        report["guideDrawRecording"] = {
            {"schema", "guide-draw-recording-v1"},
            {"scope", "measured-retired-frame-recorded-commands"},
            {"knownSamples", guide.knownSamples},
            {"unknownSamples", window.measured() - guide.knownSamples},
            {"recordedViewSamples", views},
            {"allViewsSamples", guide.allViewsSamples},
        };
    }
    const auto& graph = window.graphPasses();
    if (graph.enabled()) {
        const auto& unknown = graph.unknownReasons();
        Json passes = Json::array();
        for (const auto& pass : graph.passes()) passes.push_back({
            {"name", pass.name()}, {"samples", pass.samples},
            {"averageMs", pass.totalMs / pass.samples}, {"maxMs", pass.maxMs},
            {"imageBarrierAverage", double(pass.imageBarriers) / pass.samples},
            {"bufferBarrierAverage", double(pass.bufferBarriers) / pass.samples},
        });
        report["graphPassTiming"] = {
            {"schema", "graph-pass-retired-cohort-v1"},
            {"scope", "measured-retired-submissions-by-native-serial"},
            {"intervalScope", "top-before-pass-barriers-to-bottom-after-pass"},
            {"enabled", true}, {"knownSamples", graph.knownSamples()},
            {"unknownSamples", graph.unknownSamples()},
            {"unknownReasons", {{"missing", unknown[0]}, {"identity", unknown[1]},
                {"truncated", unknown[2]}, {"invalid", unknown[3]},
                {"capacity", unknown[4]}, {"allocation", unknown[5]}}},
            {"targetGeneration", graph.targetGeneration()},
            {"firstNativeSubmissionSerial", graph.firstNativeSerial()},
            {"lastNativeSubmissionSerial", graph.lastNativeSerial()},
            {"graphAverageMs", graph.knownSamples() ? Json(graph.averageGraphMs()) : Json(nullptr)},
            {"passes", std::move(passes)},
            {"limits", "Opt-in graph queries include barriers and GPU dependencies; pass intervals may overlap. "
                       "Means use present-pass samples; absent passes are not zero. "
                       "Fused scene/HUD/resolve remains one pass; no final query drain or display/thermal timing."},
        };
    }
    const auto& image = id.workload.imageFormation;
    if (window.lastSubmission() != 0 && image.known) {
        if (!image.valid() || !recipe.known ||
            image.autoExposureEnabled != recipe.autoExposureEnabled ||
            (image.domain == mgfx::vk::GpuImageDomain::DirectFragment) != recipe.direct())
            throw std::runtime_error("recorded image formation conflicts with retired recipe");
        report["identity"]["imageFormation"] = recordedImageFormationJson(image);
    }
    const auto& syntheticView = id.workload.syntheticView;
    if (window.lastSubmission() != 0 && syntheticView.known) {
        if (!syntheticView.valid() || !recipe.known || recipe.presentation.taa ||
            id.workload.views != syntheticView.eyes.size() ||
            metadata.platform != "quest-openxr-synthetic-render-test")
            throw std::runtime_error("recorded synthetic view conflicts with retired workload");
        report["identity"]["syntheticView"] = recordedSyntheticViewJson(syntheticView);
    }
    if (!metadata.automationRunToken.empty()) {
        if (metadata.platform != "quest-openxr-synthetic-render-test")
            throw std::runtime_error("launch correlation is only valid for Quest diagnostic profiles");
        report["metadata"]["automationRunToken"] = metadata.automationRunToken;
        report["metadata"]["automationOutputDirectory"] =
            questAutomationRelativeDirectory(metadata.automationRunToken);
    }
    if (!metadata.sceneIdentity.room.empty())
        report["metadata"]["scene"] = sceneWorkloadIdentityJson(metadata.sceneIdentity);
    if (metadata.room01sRenderRecipe)
        report["metadata"]["room01sRenderRecipe"] = room01sRenderRecipeName(*metadata.room01sRenderRecipe);
    if (metadata.room01sVisualRecipe) {
        const auto& visual = *metadata.room01sVisualRecipe;
        if (!isRoom01sVisualWorkload(metadata.sceneIdentity.room) || !visual.valid() || (window.lastSubmission() != 0 &&
            (visual.deviceGeneration != window.device() || visual.renderer != id.workload.renderer)))
            throw std::runtime_error("visual recipe metadata conflicts with retired renderer/device");
        report["metadata"]["room01sVisualRecipe"] = room01sVisualStampJson(visual);
    }
    if (metadata.xrFragmentDensityBackend != mgfx::vk::FragmentDensityBackend::Existing ||
        metadata.xrFixedFoveation.has_value()) {
        if (!metadata.xrFixedFoveation.has_value() ||
            metadata.xrFragmentDensityBackend != mgfx::vk::FragmentDensityBackend::FragmentDensityMap) {
            throw std::runtime_error("fixed foveation metadata requires both FragmentDensityMap backend and active state");
        }
        const auto& foveation = *metadata.xrFixedFoveation;
        report["metadata"]["xrFixedFoveation"] = {
            {"backend", mgfx::vk::fragmentDensityBackendName(metadata.xrFragmentDensityBackend)},
            {"requestedLevel", mgfx::vk::xrFixedFoveationLevelName(foveation.requested.level)},
            {"appliedLevel", mgfx::vk::xrFixedFoveationLevelName(foveation.appliedLevel)},
            {"subsampledViews", ((foveation.requestedColorImageFlags & VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT) != 0)},
            {"densityMapFormat", static_cast<std::int32_t>(foveation.requested.mapFormat)},
        };
    }
    if (series && series->enabled()) {
        Json windows = Json::array();
        const auto count = series->completed() +
            ((!series->complete() && series->completed() < GfxProfileSeries::kMaxWindows) ? 1u : 0u);
        for (std::uint32_t i = 0; i < count; ++i)
            windows.push_back(Json::parse(makeGfxProfileReport(series->window(i), metadata)));
        report["series"] = {{"schema", "mdojoxr.gfx-profile-series.v1"},
            {"status", series->complete() ? "complete" : (series->terminal() ? "failed" : "running")},
            {"reason", series->reason()},
            {"targetWindows", series->target()}, {"completedWindows", series->completed()},
            {"workloadProgression", "continuous-canonical-script-no-reset"}, {"windows", windows}};
    }
    return report.dump();
}

bool publishGfxProfileReport(const std::string& path, const GfxProfileWindow& window,
                           const GfxProfileMetadata& metadata, const GfxProfileSeries* series) noexcept {
    if (!window.enabled()) return true;
    try {
        const std::string text = makeGfxProfileReport(window, metadata, series);
        std::error_code error;
        const auto parent = std::filesystem::path(path).parent_path();
        if (!parent.empty()) std::filesystem::create_directories(parent, error);
        const bool published = !path.empty() && !error && writeSidecarText(path, text + "\n");
        std::printf("[mdojoxr] gfx-profile %s file=%s publication=%s\n",
                    gfxProfileStatusName(window.status()), path.c_str(),
                    published ? "ok" : "failed");
#ifdef __ANDROID__
        constexpr std::size_t kMaxLogcatChunk = 600;
        if (text.size() <= kMaxLogcatChunk) {
            __android_log_print(published ? ANDROID_LOG_INFO : ANDROID_LOG_WARN, "mDojoXR",
                                "gfx-profile publication=%s %s", published ? "ok" : "failed",
                                text.c_str());
        } else {
            const std::size_t totalChunks = (text.size() + kMaxLogcatChunk - 1) / kMaxLogcatChunk;
            for (std::size_t i = 0; i < totalChunks; ++i) {
                const std::size_t offset = i * kMaxLogcatChunk;
                const std::size_t len = std::min(kMaxLogcatChunk, text.size() - offset);
                __android_log_print(published ? ANDROID_LOG_INFO : ANDROID_LOG_WARN, "mDojoXR",
                                    "gfx-profile publication=%s [%zu/%zu] %.*s",
                                    published ? "ok" : "failed",
                                    i + 1, totalChunks,
                                    static_cast<int>(len), text.data() + offset);
            }
        }
#endif
        return published;
    } catch (...) {
        std::fprintf(stderr, "[mdojoxr] gfx-profile report publication failed\n");
#ifdef __ANDROID__
        __android_log_print(ANDROID_LOG_WARN, "mDojoXR", "gfx-profile publication failed");
#endif
        return false;
    }
}

} // namespace mdojo
