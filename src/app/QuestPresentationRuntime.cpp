#include "app/QuestPresentationRuntime.h"

#include <exception>

#include <utility>


namespace mdojo {
namespace {

[[nodiscard]] mgfx::vk::Context::CreateInfo makeQuestContextCreateInfo(
    const QuestPresentationRecipe& recipe, void* androidVm, void* androidActivity) {
    mgfx::vk::Context::CreateInfo info{};
    info.appName = "mDojoXR";
    info.title = "mDojoXR Quest";
    info.enableValidation = recipe.enableValidation;
    info.enableXR = true;
    info.requireXR = true;
    info.xrDisplayRefreshRateHz = resolveQuestEffectiveRequestedRefreshHz(recipe);
    info.pipelineCachePath = recipe.pipelineCachePath;
    info.xrDiagnosticTest = recipe.automatedTest;
    if (recipe.diagnosticHeadYaw) {
        if (!recipe.automatedTest)
            throw std::invalid_argument("fixed diagnostic view requires automation");
        info.xrDiagnosticViewRecipe.yawRadians.fill(*recipe.diagnosticHeadYaw);
        info.xrDiagnosticViewRecipe.yawRadians[0] = 0.0f;
        info.xrDiagnosticViewRecipe.yawBoundariesSeconds[0] = recipe.diagnosticHeadYawStartSeconds;
        if (recipe.spatialDiagnosticView) {
            if (!recipe.diagnosticPose.valid()) throw std::invalid_argument("invalid spatial diagnostic pose");
            info.xrDiagnosticViewRecipe.revision = 2;
            info.xrDiagnosticViewRecipe.pitchRadians = recipe.diagnosticPose.pitchRadians;
            info.xrDiagnosticViewRecipe.headHeightM = recipe.diagnosticPose.headHeightM;
            info.xrDiagnosticViewRecipe.headOffsetM = {recipe.diagnosticPose.x, recipe.diagnosticPose.z};
        }
    }
    info.xrEyeRenderScale = recipe.eyeRenderScale;
    if (const auto fixed = resolveQuestFixedEyeExtent(
            recipe.eyeResolution, recipe.eyeRenderScale, recipe.generation.sceneRenderScale)) {
        info.xrFixedEyeExtent = VkExtent2D{fixed->width, fixed->height};
    }
    info.nativeSurfaceMode = mgfx::vk::NativeSurfaceMode::None;
    info.androidVm = androidVm;
    info.androidActivity = androidActivity;
    info.fragmentDensityRequest = recipe.fragmentDensityRequest;
    info.xrFixedFoveation = recipe.fixedFoveation;
    return info;
}

[[nodiscard]] mgfx::vk::XRSwapchain& requireQuestCompositor(
    mgfx::vk::Context& context) {
    mgfx::vk::XRSwapchain* compositor = context.xrSwapchain();
    if (!context.hasXR() || compositor == nullptr) {
        throw std::runtime_error(
            "Quest presentation requires a live graphics-backed OpenXR compositor");
    }
    return *compositor;
}

}  // namespace

QuestFrameScope::QuestFrameScope(QuestPresentationRuntime& runtime)
    : m_runtime(&runtime), m_transaction(&runtime.m_compositor) {
    (void)m_transaction.prepare();
}

bool QuestFrameScope::frameBegun() const noexcept {
    return m_runtime != nullptr && m_runtime->m_compositor.frameReceipt().frameBegun;
}

bool QuestFrameScope::shouldRender() const noexcept {
    if (m_runtime == nullptr) return false;
    const mgfx::vk::XRFrameReceipt& receipt = m_runtime->m_compositor.frameReceipt();
    return receipt.frameBegun && m_runtime->m_compositor.shouldRender() && !receipt.failed();
}

mgfx::vk::XRFrameReceipt QuestFrameScope::receipt() const noexcept {
    return m_runtime != nullptr
        ? m_runtime->m_compositor.frameReceipt()
        : mgfx::vk::XRFrameReceipt{};
}

mgfx::vk::XRFrameReceipt QuestFrameScope::finish() noexcept {
    m_transaction.finish();
    return receipt();
}

QuestPresentationRecipe resolveQuestPresentationRecipe(
    QuestPresentationRecipe recipe,
    std::span<const float> supportedRefreshRates) {
    if (!recipe.adaptiveRefresh) return recipe;
    const bool liveCapture = recipe.liveCaptureActive || questLiveCaptureActive();
    const QuestAdaptiveRefreshPlan plan = resolveQuestAdaptiveRefreshPlan(
        recipe.generation.roomAssetPath,
        recipe.generation.graphics,
        recipe.foveationMode,
        recipe.foveationExplicit,
        liveCapture,
        recipe.eyeResolution,
        recipe.eyeRenderScale,
        recipe.generation.sceneRenderScale,
        supportedRefreshRates);
    recipe.displayRefreshRateHz = plan.effectiveRefreshHz;
    recipe.foveationMode = plan.foveationMode;
    if (plan.foveationMode != QuestFoveationMode::Off) {
        const QuestFoveationPlan foveationPlan = resolveQuestFoveationPlan(
            plan.foveationMode,
            recipe.generation.roomAssetPath,
            recipe.generation.graphics,
            recipe.eyeResolution,
            recipe.eyeRenderScale,
            recipe.generation.sceneRenderScale);
        recipe.fragmentDensityRequest = foveationPlan.fragmentDensityRequest;
        recipe.fixedFoveation = foveationPlan.fixedFoveation;
    } else {
        recipe.fragmentDensityRequest = {};
        recipe.fixedFoveation = std::nullopt;
    }
    return recipe;
}

QuestPresentationRuntime::QuestPresentationRuntime(
    void* androidVm, void* androidActivity, QuestPresentationRecipe recipe,
    std::uint64_t deviceGeneration)
    : m_recipe(resolveQuestPresentationRecipe(std::move(recipe))),
      m_deviceGeneration(deviceGeneration),
      m_context(makeQuestContextCreateInfo(m_recipe, androidVm, androidActivity)),
      m_compositor(requireQuestCompositor(m_context)),
      m_frameLoop(m_context, m_compositor, m_recipe.frameLoop),
      m_generation(m_context, m_frameLoop, m_recipe.generation),
      m_trackingSource(m_compositor) {}

QuestPresentationRuntime::~QuestPresentationRuntime() {
    (void)retire();
}

VkResult QuestPresentationRuntime::retire() noexcept {
    if (m_retired) return m_retirementResult;
    m_retired = true;
    m_frameLoop.cancelCaptures();
    m_retirementResult = m_frameLoop.waitIdleChecked();
    return m_retirementResult;
}

GraphicsQualityTransitionReceipt
QuestPresentationRuntime::transitionGraphicsQuality(
    ResolvedGraphicsQuality requested) {
    if (m_retired) {
        GraphicsQualityTransitionReceipt receipt;
        receipt.requested = requested;
        receipt.effective = m_recipe.generation.graphics;
        receipt.qualityGeneration = m_generation.qualityGeneration();
        receipt.status = GraphicsQualityTransitionStatus::Rejected;
        receipt.failure = GraphicsQualityTransitionFailure::RuntimeRetired;
        receipt.phase = GraphicsQualityTransitionPhase::Admission;
        receipt.presentationResult = VK_ERROR_INITIALIZATION_FAILED;
        receipt.setDiagnostic("Quest presentation runtime is retired");
        return receipt;
    }

    GraphicsQualityTransitionReceipt receipt =
        m_generation.transitionGraphicsQuality(requested);
    if (receipt.effectiveChanged()) {
        // The generation is already committed. Mirror only the changed value;
        // copying unchanged paths/strings here could throw after publication.
        m_recipe.generation.graphics = receipt.effective;
    }
    return receipt;
}

}  // namespace mdojo
