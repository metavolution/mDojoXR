#pragma once
// Declared engine baseline: mGFX-v0.2.0-alpha01 (2026-11-10).

#include "mgfx/Engine.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/Swapchain.h"
#include "mgfx/vk/Window.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace mgfx {

// Value-only construction recipe for a replaceable Vulkan presentation island.
//
// Educational model:
//   durable platform Window
//       -> replaceable Context -> Swapchain -> FrameLoop -> Engine
//
// No live Vulkan handle is stored in the recipe, so the same semantic/native
// presentation configuration can rebuild a new logical-device generation.
struct PresentationDeviceHostRecipe final {
    int width = 2560;
    int height = 1440;
    std::string title = "mGFX";
    std::string appName = "mGFX";
    std::uint32_t appVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
    bool enableValidation = true;
    bool enableXR = false;
    bool desktopFullscreenWindowed = true;
    bool preferX11CurrentMode = true;

    // Stable physical-adapter identity. The first successful construction
    // fills this automatically when it is not supplied. Every later logical-
    // device generation is pinned to the same UUID, preventing a surviving
    // OpenCL context from being silently paired with a different Vulkan GPU.
    std::optional<vk::PhysicalDeviceUuid> physicalDeviceUuid{};

    vk::Swapchain::CreateInfo swapchain{};
    vk::FrameLoop::CreateInfo frameLoop{};
    Engine::Config engine{};

    // Engine::Config retains historical const-char* fields. Own their backing
    // strings here so reconstruction never preserves pointers into caller stack
    // frames or temporary command-line storage.
    std::string shaderBinaryDirectory;
    std::string shaderSourceDirectory;
    std::string fontPath;
};

enum class PresentationDeviceRecoveryStatus : std::uint8_t {
    Recovered,
    DeviceReconstructionRequired,
    Failed,
};

struct PresentationDeviceRecoveryResult final {
    PresentationDeviceRecoveryStatus status = PresentationDeviceRecoveryStatus::Failed;
    VkResult nativeResult = VK_SUCCESS;
    std::uint64_t deviceGeneration = 0U;
    std::uint64_t surfaceGeneration = 0U;
    std::string diagnostic;

    [[nodiscard]] bool recovered() const noexcept {
        return status == PresentationDeviceRecoveryStatus::Recovered;
    }
};

// Generic owner of the mGFX native presentation lifetime. Application/domain
// state belongs above this object. In particular, mathematical/OpenCL producers
// should survive reconstructDevice() whenever their own device remains valid.
class PresentationDeviceHost final {
public:
    explicit PresentationDeviceHost(PresentationDeviceHostRecipe recipe);
    ~PresentationDeviceHost() = default;

    PresentationDeviceHost(const PresentationDeviceHost&) = delete;
    PresentationDeviceHost& operator=(const PresentationDeviceHost&) = delete;

    [[nodiscard]] bool hasDeviceIsland() const noexcept {
        return context_ && swapchain_ && frameLoop_ && engine_;
    }

    [[nodiscard]] vk::Window& window() noexcept { return *window_; }
    [[nodiscard]] const vk::Window& window() const noexcept { return *window_; }
    [[nodiscard]] vk::Context& context() noexcept { return *context_; }
    [[nodiscard]] const vk::Context& context() const noexcept { return *context_; }
    [[nodiscard]] vk::Swapchain& swapchain() noexcept { return *swapchain_; }
    [[nodiscard]] const vk::Swapchain& swapchain() const noexcept { return *swapchain_; }
    [[nodiscard]] vk::FrameLoop& frameLoop() noexcept { return *frameLoop_; }
    [[nodiscard]] const vk::FrameLoop& frameLoop() const noexcept { return *frameLoop_; }
    [[nodiscard]] Engine& engine() noexcept { return *engine_; }
    [[nodiscard]] const Engine& engine() const noexcept { return *engine_; }
    [[nodiscard]] const PresentationDeviceHostRecipe& recipe() const noexcept { return recipe_; }
    [[nodiscard]] std::uint64_t deviceGeneration() const noexcept { return deviceGeneration_; }

    // Fold current framebuffer size and mutable renderer quality requests back
    // into a handle-free reconstruction recipe.
    [[nodiscard]] PresentationDeviceHostRecipe recipeForReconstruction() const;

    // Same-device WSI recovery. Queue incompatibility/device loss escalates to
    // DeviceReconstructionRequired rather than being hidden inside this helper.
    [[nodiscard]] PresentationDeviceRecoveryResult recoverSurface();

    // Replace Context -> Swapchain -> FrameLoop -> Engine while preserving the
    // durable Window. Callers must detach all imports/resources that refer to
    // the retiring logical device before invoking this transaction.
    [[nodiscard]] PresentationDeviceRecoveryResult reconstructDevice();

private:
    void buildDeviceIsland();
    void destroyDeviceIsland() noexcept;

    PresentationDeviceHostRecipe recipe_{};
    std::unique_ptr<vk::Window> window_{};
    std::unique_ptr<vk::Context> context_{};
    std::unique_ptr<vk::Swapchain> swapchain_{};
    std::unique_ptr<vk::FrameLoop> frameLoop_{};
    std::unique_ptr<Engine> engine_{};
    std::uint64_t deviceGeneration_ = 0U;
};

} // namespace mgfx
