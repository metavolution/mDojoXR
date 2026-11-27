#include "mgfx/PresentationDeviceHost.h"

#include "mgfx/vk/PresentationRecovery.h"

#include <exception>
#include <limits>
#include <stdexcept>
#include <utility>

namespace mgfx {

PresentationDeviceHost::PresentationDeviceHost(PresentationDeviceHostRecipe recipe)
    : recipe_(std::move(recipe)) {
    window_ = std::make_unique<vk::Window>(vk::Window::CreateInfo{
        .width = recipe_.width,
        .height = recipe_.height,
        .title = recipe_.title.c_str(),
        .fullscreenWindowed = recipe_.desktopFullscreenWindowed,
        .preferX11CurrentMode = recipe_.preferX11CurrentMode,
    });
    buildDeviceIsland();
    deviceGeneration_ = 1U;
}

void PresentationDeviceHost::buildDeviceIsland() {
    vk::Context::CreateInfo contextInfo{};
    contextInfo.width = recipe_.width;
    contextInfo.height = recipe_.height;
    contextInfo.title = recipe_.title.c_str();
    contextInfo.appName = recipe_.appName.c_str();
    contextInfo.appVersion = recipe_.appVersion;
    contextInfo.enableValidation = recipe_.enableValidation;
    contextInfo.enableXR = recipe_.enableXR;
    contextInfo.instanceExtensions = vk::Window::requiredInstanceExtensions();
    contextInfo.surfaceFactory = [this](VkInstance instance) {
        return window_->createSurface(instance);
    };
    contextInfo.framebufferSizeProvider = [this] {
        return window_->framebufferSize();
    };
    contextInfo.shouldCloseCallback = [this] {
        return window_->shouldClose();
    };
    contextInfo.pollEventsCallback = [this] {
        window_->pollEvents();
    };
    contextInfo.waitEventsCallback = [this] {
        window_->waitEvents();
    };
    contextInfo.consumeResizedCallback = [this] {
        return window_->consumeResizedFlag();
    };
    if (!recipe_.shaderBinaryDirectory.empty()) {
        contextInfo.shaderBinaryDirectory = recipe_.shaderBinaryDirectory;
    }
    contextInfo.forcePhysicalDeviceUuid = recipe_.physicalDeviceUuid;

    context_ = std::make_unique<vk::Context>(contextInfo);
    const vk::PhysicalDeviceUuid selectedUuid =
        vk::queryPhysicalDeviceUuid(context_->device().physical());
    if (recipe_.physicalDeviceUuid && *recipe_.physicalDeviceUuid != selectedUuid) {
        throw std::runtime_error(
            "PresentationDeviceHost selected a Vulkan physical device that violates the pinned UUID");
    }
    recipe_.physicalDeviceUuid = selectedUuid;
    swapchain_ = std::make_unique<vk::Swapchain>(*context_, recipe_.swapchain);
    frameLoop_ = std::make_unique<vk::FrameLoop>(*context_, *swapchain_, recipe_.frameLoop);

    // Rebind legacy pointer fields only after recipe_ reached its final address.
    recipe_.engine.shaderSourceDir = recipe_.shaderSourceDirectory.empty()
        ? nullptr : recipe_.shaderSourceDirectory.c_str();
    recipe_.engine.text.fontPath = recipe_.fontPath.empty()
        ? nullptr : recipe_.fontPath.c_str();
    engine_ = std::make_unique<Engine>(*context_, *swapchain_, *frameLoop_, recipe_.engine);
}

void PresentationDeviceHost::destroyDeviceIsland() noexcept {
    engine_.reset();
    frameLoop_.reset();
    swapchain_.reset();
    context_.reset();
}

PresentationDeviceHostRecipe PresentationDeviceHost::recipeForReconstruction() const {
    PresentationDeviceHostRecipe recipe = recipe_;
    const auto [framebufferWidth, framebufferHeight] = window_->framebufferSize();
    if (framebufferWidth > 0 && framebufferHeight > 0) {
        recipe.width = framebufferWidth;
        recipe.height = framebufferHeight;
    }
    if (engine_) {
        recipe.engine.sceneRenderScale = engine_->requestedSceneRenderScale();
    }
    return recipe;
}

PresentationDeviceRecoveryResult PresentationDeviceHost::recoverSurface() {
    PresentationDeviceRecoveryResult result{};
    result.deviceGeneration = deviceGeneration_;
    if (!hasDeviceIsland()) {
        result.nativeResult = VK_ERROR_INITIALIZATION_FAILED;
        result.diagnostic = "presentation device island is unavailable";
        return result;
    }

    const vk::SurfaceRecoveryResult native =
        vk::recoverPresentationSurface(*context_, *frameLoop_);
    result.nativeResult = native.nativeResult;
    result.surfaceGeneration = native.surfaceGeneration;
    result.diagnostic = native.diagnostic;

    switch (native.status) {
    case vk::SurfaceRecoveryStatus::Recovered:
        result.status = PresentationDeviceRecoveryStatus::Recovered;
        break;
    case vk::SurfaceRecoveryStatus::DeviceReconstructionRequired:
        result.status = PresentationDeviceRecoveryStatus::DeviceReconstructionRequired;
        break;
    case vk::SurfaceRecoveryStatus::Failed:
        result.status = PresentationDeviceRecoveryStatus::Failed;
        break;
    }
    return result;
}

PresentationDeviceRecoveryResult PresentationDeviceHost::reconstructDevice() {
    PresentationDeviceRecoveryResult result{};
    result.deviceGeneration = deviceGeneration_;
    if (deviceGeneration_ == std::numeric_limits<std::uint64_t>::max()) {
        result.nativeResult = VK_ERROR_TOO_MANY_OBJECTS;
        result.diagnostic = "logical-device generation namespace exhausted";
        return result;
    }

    PresentationDeviceHostRecipe nextRecipe = recipeForReconstruction();
    destroyDeviceIsland();
    recipe_ = std::move(nextRecipe);

    try {
        buildDeviceIsland();
        ++deviceGeneration_;
        result.status = PresentationDeviceRecoveryStatus::Recovered;
        result.nativeResult = VK_SUCCESS;
        result.deviceGeneration = deviceGeneration_;
        result.surfaceGeneration = context_->surfaceGeneration();
        result.diagnostic = "logical Vulkan device island reconstructed";
        return result;
    } catch (const std::exception& error) {
        destroyDeviceIsland();
        result.nativeResult = VK_ERROR_INITIALIZATION_FAILED;
        result.diagnostic = error.what();
        return result;
    } catch (...) {
        destroyDeviceIsland();
        result.nativeResult = VK_ERROR_UNKNOWN;
        result.diagnostic = "unknown exception during logical-device reconstruction";
        return result;
    }
}

} // namespace mgfx
