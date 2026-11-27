#include "app/DesktopPresentationRuntime.h"

#include <cstdio>
#include <utility>

namespace mdojo {
namespace {

[[nodiscard]] mgfx::vk::Context::CreateInfo makeContextCreateInfo(
    const DesktopPresentationRecipe& recipe, mgfx::vk::Window& hostWindow) {
    mgfx::vk::Context::CreateInfo info{};
    info.width = recipe.width;
    info.height = recipe.height;
    info.title = recipe.title.c_str();
    info.instanceExtensions = mgfx::vk::Window::requiredInstanceExtensions();
    info.surfaceFactory = [&hostWindow](VkInstance instance) {
        return hostWindow.createSurface(instance);
    };
    info.framebufferSizeProvider = [&hostWindow] { return hostWindow.framebufferSize(); };
    info.shouldCloseCallback = [&hostWindow] { return hostWindow.shouldClose(); };
    info.pollEventsCallback = [&hostWindow] { hostWindow.pollEvents(); };
    info.waitEventsCallback = [&hostWindow] { hostWindow.waitEvents(); };
    info.consumeResizedCallback = [&hostWindow] {
        return hostWindow.consumeResizedFlag();
    };
    return info;
}

}  // namespace

DesktopPresentationRuntime::DesktopPresentationRuntime(
    mgfx::vk::Window& hostWindow, DesktopPresentationRecipe recipe,
    std::uint64_t deviceGeneration)
    : m_recipe(std::move(recipe)),
      m_deviceGeneration(deviceGeneration),
      m_context(makeContextCreateInfo(m_recipe, hostWindow)),
      m_swapchain(m_context, m_recipe.swapchain),
      m_frameLoop(m_context, m_swapchain, m_recipe.frameLoop),
      m_generation(m_context, m_frameLoop, m_recipe.generation) {
    // Observe the actual messenger after complete construction, including island
    // reconstruction. Requested validation alone cannot attest an active sink.
    std::printf("[mdojoxr] desktop validation: active=%d\n",
                m_context.instance().validationEnabled() ? 1 : 0);
}

DesktopPresentationRuntime::~DesktopPresentationRuntime() {
    // Destruction is a safety net, not the normal evidence path. Active hosts
    // call retire() explicitly so a teardown failure is observable before the
    // runtime disappears. The call remains idempotent for exception unwinding.
    (void)retire();
}

VkResult DesktopPresentationRuntime::retire() noexcept {
    if (m_retired) return m_retirementResult;
    m_retired = true;
    // No capture can be attributed to a later simulation step after the
    // presentation island is retired. The app preserves its own evidence
    // state; FrameLoop only releases GPU-owned readback resources here.
    m_frameLoop.cancelCaptures();
    m_retirementResult = m_frameLoop.waitIdleChecked();
    return m_retirementResult;
}

GraphicsQualityTransitionReceipt
DesktopPresentationRuntime::transitionGraphicsQuality(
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
        receipt.setDiagnostic("desktop presentation runtime is retired");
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

SurfaceRecoveryResult DesktopPresentationRuntime::recoverSurface() {
    const VkResult retireResult = m_frameLoop.retireForSurfaceReplacement();
    if (retireResult == VK_ERROR_DEVICE_LOST) {
        return {SurfaceRecoveryDisposition::DeviceReconstructionRequired,
                retireResult, m_context.surfaceGeneration()};
    }
    if (retireResult != VK_SUCCESS) {
        return {SurfaceRecoveryDisposition::Failed,
                retireResult, m_context.surfaceGeneration()};
    }

    const mgfx::vk::SurfaceReplacementOutcome replacement =
        m_context.replaceSurfaceForPresentation();
    if (!replacement.preservedDeviceUsable()) {
        return {SurfaceRecoveryDisposition::DeviceReconstructionRequired,
                replacement.result, replacement.generation};
    }
    if (!m_frameLoop.resumeAfterSurfaceReplacement()) {
        return {SurfaceRecoveryDisposition::Failed,
                VK_ERROR_INITIALIZATION_FAILED, replacement.generation};
    }
    return {SurfaceRecoveryDisposition::Resumed,
            VK_SUCCESS, replacement.generation};
}

}  // namespace mdojo
