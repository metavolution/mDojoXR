#pragma once

// One app-owned desktop Vulkan generation. The recipe contains only durable
// values; the runtime contains every object whose lifetime depends on the
// current logical device. DojoApp may borrow the narrow accessors during this
// migration, but must not retain their references across runtime destruction.

#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>

#include <vulkan/vulkan.h>

#include "app/GraphicsQualityPolicy.h"
#include "app/GfxProfileReport.h"
#include "app/GraphicsQualityTransition.h"
#include "app/PresentationFrameReceipt.h"
#include "app/PresentationCaptureStamp.h"
#include "app/PresentationCaptureStampResolver.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/Swapchain.h"
#include "mgfx/vk/Window.h"
#include "render/DojoPresentationGeneration.h"

namespace mdojo {

struct DesktopPresentationRecipe {
    int width = 2560;
    int height = 1440;
    std::string title = "mDojoXR";

    mgfx::vk::Swapchain::CreateInfo swapchain{};
    mgfx::vk::FrameLoop::CreateInfo frameLoop{};
    // Quality/content ownership is transport-neutral. WSI settings above say
    // how frames reach the desktop; this value says what renderer+scene
    // generation should exist on that transport.
    DojoPresentationGenerationConfig generation{};
};

enum class SurfaceRecoveryDisposition : std::uint8_t {
    Resumed,
    DeviceReconstructionRequired,
    Failed,
};

struct SurfaceRecoveryResult {
    SurfaceRecoveryDisposition disposition = SurfaceRecoveryDisposition::Failed;
    VkResult result = VK_ERROR_INITIALIZATION_FAILED;
    std::uint64_t surfaceGeneration = 0;
};

class DesktopPresentationRuntime {
public:
    DesktopPresentationRuntime(mgfx::vk::Window& hostWindow,
                               DesktopPresentationRecipe recipe,
                               std::uint64_t deviceGeneration = 1);
    ~DesktopPresentationRuntime();

    DesktopPresentationRuntime(const DesktopPresentationRuntime&) = delete;
    DesktopPresentationRuntime& operator=(const DesktopPresentationRuntime&) = delete;
    DesktopPresentationRuntime(DesktopPresentationRuntime&&) = delete;
    DesktopPresentationRuntime& operator=(DesktopPresentationRuntime&&) = delete;

    [[nodiscard]] const DesktopPresentationRecipe& recipe() const noexcept { return m_recipe; }

    // Transitional, frame-scoped access only. These make the existing
    // composition loop migrate without making DojoApp a resource owner.
    [[nodiscard]] mgfx::vk::Context& context() noexcept { return m_context; }
    [[nodiscard]] mgfx::vk::Swapchain& swapchain() noexcept { return m_swapchain; }
    [[nodiscard]] mgfx::vk::FrameLoop& frameLoop() noexcept { return m_frameLoop; }
    [[nodiscard]] DojoSceneAssetStatus sceneAssetStatus() const {
        return m_generation.sceneAssetStatus();
    }
    [[nodiscard]] const std::string& roomSourcePath() const noexcept {
        return m_generation.scene().roomSourcePath();
    }
    [[nodiscard]] const std::string& roomName() const noexcept {
        return m_generation.scene().roomName();
    }

    // Explicit cold-path metadata snapshot for an operator-selected profile.
    [[nodiscard]] GfxProfileMetadata gfxProfileMetadata() const {
        const auto& properties = m_context.device().properties();
        const auto& graphics = m_generation.config().graphics;
        const auto& style = m_generation.scene().stylePublicationIdentity();
        const auto assets = m_generation.sceneAssetStatus();
        return {
            .platform = "desktop-wsi", .gpu = properties.deviceName,
            .vendorId = properties.vendorID, .deviceId = properties.deviceID,
            .driverVersion = properties.driverVersion, .apiVersion = properties.apiVersion,
            .graphicsProfile = std::string(graphics.profileName()),
            .graphicsDetail = std::string(graphics.detailName()),
            .qualityGeneration = m_generation.qualityGeneration(),
            .styleSha256 = style.sha256, .verifiedTextureBytes = style.verifiedTextureCacheBytes,
            .roomState = dojoRoomAssetStateName(assets.room),
            .saberState = dojoSaberAssetStateName(assets.saber),
            .roomPathFingerprint = assets.roomSourcePathFingerprint,
            .desktopPresentMode = static_cast<std::uint32_t>(m_swapchain.presentMode()),
            .cpuTimingEnabled = mgfx::vk::frameTimingDiagnosticsEnabled(),
            .sceneIdentity = adoptedSceneWorkloadIdentity(
                m_generation.scene().sceneAdoptionFacts(), graphics.scene.astraBudget),
            .presentationPlan = m_generation.presentationPathPlan(),
            .room01sRenderRecipe = graphics.room01sRecipe,
            .room01sVisualRecipe = m_generation.room01sVisualStamp(m_deviceGeneration),
        };
    }

    [[nodiscard]] std::uint64_t qualityGeneration() const noexcept {
        return m_generation.qualityGeneration();
    }

    // Copied cumulative recording observations for the current generation.
    [[nodiscard]] mgfx::DrawCommandCounts meshDrawCommandCounts() const noexcept {
        return m_generation.meshDrawCommandCounts();
    }

    // This graph-owned last-good value can be stale. Inspect synchronously,
    // join by native serial and generation, and do not retain across render,
    // presentation replacement/recovery or retirement.
    [[nodiscard]] const mgfx::RenderFrameGpuTelemetry& lastRenderGpuTelemetry() const noexcept {
        return m_generation.lastRenderGpuTelemetry();
    }
    [[nodiscard]] bool gpuPassTimingEnabled() const noexcept {
        return m_generation.gpuPassTimingEnabled();
    }
    [[nodiscard]] std::uint64_t gpuTimingRendererId() const noexcept {
        return m_generation.gpuTimingRendererId();
    }

    // Snapshot only copyable presentation facts. Screenshot readback may finish
    // after this host step, so the evidence path must never retain references
    // into a renderer/scene generation that a later quality switch can retire.
    [[nodiscard]] PresentationCaptureStamp captureStamp() const {
        return makePresentationCaptureStamp(m_generation, m_deviceGeneration);
    }

    // Replace only the quality-owned renderer/scene generation. Native window,
    // VkDevice, swapchain, FrameLoop cadence, and durable session truth remain
    // untouched. Candidate construction is transactional: failure leaves the
    // currently effective Engine + DojoScene alive and authoritative.
    [[nodiscard]] GraphicsQualityTransitionReceipt transitionGraphicsQuality(
        ResolvedGraphicsQuality requested);

    [[nodiscard]] PresentationGeneration generation() const noexcept {
        return {m_deviceGeneration, m_context.surfaceGeneration(),
                m_frameLoop.presentationSurfaceState().generation};
    }
    [[nodiscard]] bool retired() const noexcept { return m_retired; }

    // Recovery and terminal shutdown use the same host-owned retirement.
    // The first native result is retained, including failure; later calls
    // return it without repeating capture cancellation or native idle work.
    // The island stays retired after failure. The caller owns recovery policy
    // and receipt interpretation independently of durable session termination.
    [[nodiscard]] VkResult retire() noexcept;

    template <typename ComposeFn>
    [[nodiscard]] FrameReceipt renderFrame(
        const mgfx::Camera& camera, float simulationTime, ComposeFn&& compose) {
        if (m_retired) {
            throw std::logic_error("cannot render through a retired desktop presentation runtime");
        }
        const PresentationGeneration beginGeneration = generation();
        const mgfx::vk::FrameOutcome outcome =
            m_generation.render(camera, simulationTime, std::forward<ComposeFn>(compose));
        return makeFrameReceipt(
            m_frameLoop, outcome, beginGeneration, generation());
    }

    [[nodiscard]] SurfaceRecoveryResult recoverSurface();

private:
    // Declaration order expresses containment and gives reverse destruction:
    // generation(scene -> engine) -> frame loop -> swapchain -> context.
    DesktopPresentationRecipe m_recipe;
    const std::uint64_t m_deviceGeneration;
    bool m_retired = false;
    VkResult m_retirementResult = VK_SUCCESS;
    mgfx::vk::Context m_context;
    mgfx::vk::Swapchain m_swapchain;
    mgfx::vk::FrameLoop m_frameLoop;
    DojoPresentationGenerationOwner m_generation;
};

}  // namespace mdojo
