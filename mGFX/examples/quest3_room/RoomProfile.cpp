#include "RoomProfile.h"
#include "TestPattern.h"

#include <ostream>
#include <stdexcept>

#include "mgfx/vk/Context.h"

namespace quest3_room {
namespace {

const char* pathName(mgfx::PresentationPath path) {
    switch (path) {
        case mgfx::PresentationPath::HdrComposite: return "hdr-composite";
        case mgfx::PresentationPath::DirectForward: return "direct-forward";
    }
    return "unknown";
}

const char* outputLayoutName(mgfx::PresentationOutputLayout layout) {
    switch (layout) {
        case mgfx::PresentationOutputLayout::Unknown: return "unknown";
        case mgfx::PresentationOutputLayout::SingleView: return "single-view";
        case mgfx::PresentationOutputLayout::IndependentXrViews: return "independent-xr-views";
        case mgfx::PresentationOutputLayout::SharedViewports: return "shared-viewports";
    }
    return "unknown";
}

const char* tonemapName(mgfx::pbr::TonemapCurve curve) {
    using mgfx::pbr::TonemapCurve;
    switch (curve) {
        case TonemapCurve::Linear: return "linear";
        case TonemapCurve::Reinhard: return "reinhard";
        case TonemapCurve::Hejl: return "hejl";
        case TonemapCurve::Uncharted2: return "uncharted2";
        case TonemapCurve::ACES: return "aces";
        case TonemapCurve::AGX: return "agx";
        case TonemapCurve::PBRNeutral: return "pbr-neutral";
        case TonemapCurve::AGXPunchy: return "agx-punchy";
        case TonemapCurve::AGX_Full: return "agx-full";
    }
    return "unknown";
}

const char* recipeStatusName(mgfx::MeshRecipeStatus status) {
    switch (status) {
        case mgfx::MeshRecipeStatus::NotRequested: return "not-requested";
        case mgfx::MeshRecipeStatus::Ready: return "ready";
        case mgfx::MeshRecipeStatus::Pending: return "pending";
        case mgfx::MeshRecipeStatus::Refused: return "refused";
    }
    return "unknown";
}

} // namespace

const char* roomVisibilityName(RoomVisibility visibility) noexcept {
    switch (visibility) {
        case RoomVisibility::Reference: return "reference";
        case RoomVisibility::Adaptive: return "adaptive";
        case RoomVisibility::Off: return "off";
    }
    return "unknown";
}

mgfx::Engine::Config makeRoomConfig(RoomProfile profile, RoomVisibility visibility) {
    mgfx::Engine::Config config{};
    config.quality = profile == RoomProfile::QuestHigh ? mgfx::RenderQuality::questHigh()
                                                       : mgfx::RenderQuality::basic();
    config.desktopOutputLayout = mgfx::PresentationOutputLayout::SingleView;
    config.postProcess.autoExposureEnabled = false;
    config.postProcess.exposure = 1.0f;
    config.postProcess.tonemapCurve = profile == RoomProfile::QuestHigh
        ? mgfx::pbr::TonemapCurve::ACES : mgfx::pbr::TonemapCurve::Linear;
    config.validateShaderContract = true;
    config.compactInstancePipelines = false;
    config.opaqueAlphaMaskPipelines = false;
    // Change one visibility axis before resource construction. Adaptive keeps
    // the reserved owners; Off removes generic capacity and uses direct mesh
    // playback within the same HDR presentation route.
    switch (visibility) {
        case RoomVisibility::Reference: break;
        case RoomVisibility::Adaptive: config.adaptiveGenericHzb = true; break;
        case RoomVisibility::Off: config.maxCullingDrawsPerFrame = 0; break;
        default: throw std::invalid_argument("invalid room visibility policy");
    }
#ifdef MGFX_DEMO_SHADER_DIR
    config.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
    return config;
}

void writeRoomProfileReceipt(std::ostream& out, const mgfx::Engine& engine,
                             const mgfx::vk::Context& context, RoomProfile profile,
                             bool screenEnabled) {
    const auto& path = engine.presentationPathPlan();
    const auto& post = engine.postProcessSettings();
    const auto scene = engine.sceneRenderExtent();
    const auto framebuffer = context.framebufferSize();
    const auto recipes = engine.meshRecipeReport();
    const auto genericShaders = engine.genericCullingShaderArtifacts();
    const auto& config = engine.config();
    const auto memory = context.deviceMemoryBudgetSnapshot();

    out << "TV room receipt: scope=construction/config observation; not capture frame or physical presentation\n"
        << "  profile=" << (profile == RoomProfile::QuestHigh ? "quest-high" : "mapping")
        << "; source=classic-card-v1; screen=" << (screenEnabled ? "on" : "off") << '\n'
        << "  generic-visibility-policy=" << (config.maxCullingDrawsPerFrame == 0
            ? "zero-capacity" : config.adaptiveGenericHzb ? "adaptive" : "eager")
        << "; generic-culling-capacity=" << config.maxCullingDrawsPerFrame
        << "; adaptive-generic-hzb=" << config.adaptiveGenericHzb
        << "; adaptive-min-draws=" << config.minGenericDrawsForTwoPhaseHzb
        << "; adaptive-min-indices=" << config.minGenericIndicesForTwoPhaseHzb << '\n'
        << "  committed-generic-culling-hzb-pipelines=" << genericShaders.pipelineCount
        << "; committed-shader-paths=" << genericShaders.paths.size()
        << "; scope=current-owners-not-frame-execution\n"
        << "  context-accounted-live-or-reserved-bytes=" << memory.liveBytes
        << "; peak-live-or-reserved-bytes=" << memory.peakBytes
        << "; live-or-reserved-allocations=" << memory.liveAllocations
        << "; scope=selected-context-accounting-not-total-residency\n"
        << "  source-extent=" << TestPattern::width << 'x' << TestPattern::height
        << "; source=top-left sRGB RGBA8 opaque; mip-chain=generated at upload\n"
        << "  requested-output-layout=" << outputLayoutName(engine.config().desktopOutputLayout) << '\n'
        << "  device=" << context.device().deviceName() << '\n'
        << "  framebuffer=" << framebuffer.first << 'x' << framebuffer.second
        << "; scene-extent=" << scene.width << 'x' << scene.height << '\n'
        << "  requested-path=" << pathName(path.requestedPath)
        << "; admitted-path=" << pathName(path.path)
        << "; requested-samples=" << path.requestedSamples
        << "; admitted-samples=" << path.samples
        << "; blocker=" << mgfx::directForwardBlockerName(path.blocker) << '\n'
        << "  post-tonemap=" << tonemapName(post.tonemapCurve)
        << "; exposure=" << post.exposure
        << "; auto-exposure=" << (post.autoExposureEnabled ? "on" : "off")
        << "; admitted-fxaa=" << (path.fxaa ? "on" : "off")
        << "; admitted-taa=" << (path.taa ? "on" : "off") << '\n'
        << "  mesh-main=" << recipeStatusName(recipes.main.status)
        << "; selected-solid-pipelines=" << recipes.selectedOpaqueSolidPipelines
        << "; selected-mask-pipelines=" << recipes.selectedOpaqueAlphaMaskPipelines
        << "; ready-solid-lanes=" << recipes.readyOpaqueSolidRecipeLanes << '\n';
}

} // namespace quest3_room
