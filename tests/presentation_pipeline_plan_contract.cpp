#include "mgfx/PresentationPipelinePlan.h"
#include "mgfx/DrawQueue.h"
#include "mgfx/MaterialLibrary.h"
#include "mgfx/pbr/CameraSnapshot.h"
#include "app/QuestFoveationPolicy.h"
#include <cstddef>
#include <cstdio>
#include <cstdlib>

namespace {
// Match the corresponding shipping-SPIR-V offsets checked by the shader test.
static_assert(sizeof(mgfx::pbr::ViewBlock) == 816);
static_assert(offsetof(mgfx::pbr::ViewBlock, eyePosWorld) == 528);
static_assert(offsetof(mgfx::pbr::ViewBlock, invViewProjection) == 560);
static_assert(offsetof(mgfx::pbr::ViewBlock, presentParams) == 800);
void expect(bool value, const char* message) {
    if (!value) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); }
}
}

int main() {
    using namespace mgfx;
    constexpr auto hdr = VK_FORMAT_R16G16B16A16_SFLOAT;
    constexpr auto depth = VK_FORMAT_D32_SFLOAT;
    for (auto output : {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_B8G8R8A8_SRGB}) {
        // Requested direct is insufficient: unavailable graph uses the actual
        // composite scope, including depth-less single-sample text.
        RenderQuality quality{};
        quality.presentationPath = PresentationPath::DirectForward;
        const auto fallback = resolvePresentationPathPlan(quality);
        const auto composite = resolvePresentationPipelinePlan(fallback, hdr, output, depth);
        expect(!composite.directOutput && composite.scene == RasterPipelineAttachments{hdr, depth, VK_SAMPLE_COUNT_1_BIT},
               "fallback selected direct mesh attachment recipe");
        expect(composite.text == RasterPipelineAttachments{output, VK_FORMAT_UNDEFINED, VK_SAMPLE_COUNT_1_BIT},
               "composite HUD inherited scene depth/MSAA");
        for (unsigned samples : {1u, 2u, 4u, 8u}) {
            PresentationPathPlan path{.path = PresentationPath::DirectForward, .samples = samples};
            const auto plan = resolvePresentationPipelinePlan(path, VK_FORMAT_UNDEFINED, output, depth);
            expect(plan.directOutput && plan.scene == plan.text &&
                       plan.scene == RasterPipelineAttachments{output, depth, static_cast<VkSampleCountFlagBits>(samples)},
                   "direct mesh/sky/text scope mismatch");
            const auto fdmPlan =
                resolvePresentationPipelinePlan(path, VK_FORMAT_UNDEFINED, output, depth, true);
            expect(fdmPlan.directOutput && fdmPlan.scene == fdmPlan.text &&
                       fdmPlan.scene == RasterPipelineAttachments{
                                            output, depth,
                                            static_cast<VkSampleCountFlagBits>(samples), true},
                   "direct fragment-density-map scope mismatch");
        }
    }
    for (unsigned failure = 0; failure < 8; ++failure) {
        PresentationPathPlan path{};
        auto hdrFormat = hdr, output = VK_FORMAT_R8G8B8A8_SRGB, depthFormat = depth;
        bool fragmentDensityMap = false;
        if (failure == 0) output = VK_FORMAT_UNDEFINED;
        if (failure == 1) depthFormat = VK_FORMAT_UNDEFINED;
        if (failure == 2) path.samples = 3;
        if (failure == 3) path.samples = 2;
        if (failure == 4) hdrFormat = VK_FORMAT_UNDEFINED;
        if (failure == 5 || failure == 6) {
            path.path = PresentationPath::DirectForward;
            output = failure == 5 ? VK_FORMAT_R8G8B8A8_UNORM : hdr;
        }
        if (failure == 7) fragmentDensityMap = true;
        bool rejected = false;
        try {
            (void)resolvePresentationPipelinePlan(
                path, hdrFormat, output, depthFormat, fragmentDensityMap);
        }
        catch (const std::invalid_argument&) { rejected = true; }
        expect(rejected, "incompatible scope recipe accepted");
    }

    // Verify QuestFoveationPolicy (`C05` / `U03.2`) mode parsing & resolution contract.
    {
        mdojo::QuestFoveationMode parsed = mdojo::QuestFoveationMode::Off;
        expect(mdojo::parseQuestFoveationMode("off", &parsed) &&
                   parsed == mdojo::QuestFoveationMode::Off,
               "failed to parse foveation=off");
        expect(mdojo::parseQuestFoveationMode("none", &parsed) &&
                   parsed == mdojo::QuestFoveationMode::None,
               "failed to parse foveation=none");
        expect(mdojo::parseQuestFoveationMode("low", &parsed) &&
                   parsed == mdojo::QuestFoveationMode::Low,
               "failed to parse foveation=low");
        expect(!mdojo::parseQuestFoveationMode("medium", &parsed),
               "accepted unsupported foveation mode");

        const auto offPlan = mdojo::resolveQuestFoveationPlan(
            mdojo::QuestFoveationMode::Off, mdojo::SceneMode::Room01s,
            mdojo::AppQualityPreset::MobileHigh, mdojo::PresentationVariant::Direct4,
            mdojo::QuestEyeResolutionPreset::Quest3Panel, 1.0f, 1.0f, true);
        expect(offPlan.effectiveMode == mdojo::QuestFoveationMode::Off &&
                   !offPlan.attachSwapchainCreateInfo && !offPlan.createSubsampledDirectTargets,
               "foveation=off enabled subsampled swapchain or direct targets");

        for (auto mode : {mdojo::QuestFoveationMode::None, mdojo::QuestFoveationMode::Low}) {
            const auto activePlan = mdojo::resolveQuestFoveationPlan(
                mode, mdojo::SceneMode::Room01s,
                mdojo::AppQualityPreset::MobileHigh, mdojo::PresentationVariant::Direct4,
                mdojo::QuestEyeResolutionPreset::Quest3Panel, 1.0f, 1.0f, true);
            expect(activePlan.effectiveMode == mode &&
                       activePlan.attachSwapchainCreateInfo &&
                       activePlan.createSubsampledDirectTargets &&
                       activePlan.applyFoveationProfile,
                   "Room01s MobileHigh Direct4 Quest3Panel failed to activate foveation plan");
        }

        // Non-direct or non-Room01s or non-unit scale must cleanly reject foveation.
        const auto compositeRejected = mdojo::resolveQuestFoveationPlan(
            mdojo::QuestFoveationMode::Low, mdojo::SceneMode::Room01s,
            mdojo::AppQualityPreset::MobileHigh, mdojo::PresentationVariant::Composite1,
            mdojo::QuestEyeResolutionPreset::Quest3Panel, 1.0f, 1.0f, true);
        expect(compositeRejected.effectiveMode == mdojo::QuestFoveationMode::Off &&
                   !compositeRejected.createSubsampledDirectTargets,
               "Composite1 accepted foveated subsampled direct targets");
    }

    // Verify TranslucentUnlit classification & DrawQueue translucent sub-bucket routing (`T02.1`).
    {
        pbr::MaterialScalars unlitTranslucent{};
        unlitTranslucent.flags_exposure_unlit_tonemap.z = 1.0f; // unlit
        expect(MaterialLibrary::classifyMaterialExecution(
                   unlitTranslucent, false, true, true, true, true) ==
                   MaterialExecutionClass::TranslucentUnlit,
               "direct unlit translucent material did not classify as TranslucentUnlit");
        expect(MaterialLibrary::classifyMaterialExecution(
                   unlitTranslucent, false, false, true, true, true) ==
                   MaterialExecutionClass::CorePbr,
               "composite unlit translucent material classified as TranslucentUnlit");
        expect(MaterialLibrary::classifyMaterialExecution(
                   unlitTranslucent, false, true, false, true, true) ==
                   MaterialExecutionClass::OpaqueUnlit,
               "direct unlit opaque material did not classify as OpaqueUnlit");
        expect(DrawQueue::translucentExecutionClass(MaterialExecutionClass::TranslucentUnlit) ==
                   MaterialExecutionClass::TranslucentUnlit,
               "DrawQueue dropped TranslucentUnlit sub-bucket");
        expect(DrawQueue::translucentExecutionClass(MaterialExecutionClass::OpaqueUnlit) ==
                   MaterialExecutionClass::CorePbr,
               "DrawQueue routed OpaqueUnlit into translucent unlit sub-bucket");
    }
    std::puts("presentation_pipeline_plan_contract: OK");
}
