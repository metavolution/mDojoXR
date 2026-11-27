#pragma once

// App-owned OpenXR compositor presentation island.
//
// This is intentionally the Quest analogue of DesktopPresentationRuntime, not
// a second engine or session framework. One object owns the Vulkan/OpenXR
// presentation closure while the durable mDojo session remains outside it:
//
//   Context(no WSI, graphics XR enabled)
//     -> XRSwapchain (one graphics-backed XrSession + runtime images)
//       -> FrameLoop(OpenXR transport)
//         -> DojoPresentationGenerationOwner
//           -> DojoPresentationGeneration
//             -> Engine
//               -> DojoScene
//
// Tracking is exposed through MgfxXRTrackingSource and borrowed by the durable
// pipeline through a stable RebindableXRTrackingSource owned above this replaceable
// island. The host prepares an XR frame before SessionExecution advances so
// tracking and stereo views use the same predicted display time. If the durable
// step terminates before a draw, QuestFrameScope still closes the begun XR frame
// with zero layers.

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "app/GraphicsQualityPolicy.h"
#include "app/PresentationCaptureStamp.h"
#include "app/PresentationCaptureStampResolver.h"
#include "app/GfxProfileReport.h"
#include "app/QuestAdaptiveRefreshPolicy.h"
#include "app/QuestFoveationPolicy.h"
#include "app/QuestRoomSelection.h"
#include "app/QuestEyeResolutionPolicy.h"
#include "app/XRDisplayRefreshJson.h"
#include "app/GraphicsQualityTransition.h"
#include "app/PresentationFrameReceipt.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/XRSwapchain.h"
#include "render/DojoPresentationGeneration.h"
#include "xr/MgfxXRTrackingSource.h"
#include "tracking/MockQuestViewPose.h"

namespace mdojo {

struct QuestPresentationRecipe {
    mgfx::vk::FrameLoop::CreateInfo frameLoop{};
    // Validation belongs to the OpenXR/Vulkan transport owner. Renderer+scene
    // quality/content below is shared with desktop and does not own XrSession.
    bool enableValidation = false;
    bool automatedTest = false;
    std::optional<float> diagnosticHeadYaw; // Retained across presentation recovery.
    double diagnosticHeadYawStartSeconds = 0.0;
    MockQuestViewPose diagnosticPose{};
    bool spatialDiagnosticView = false;
    QuestEyeResolution eyeResolution = QuestEyeResolution::RuntimeRecommended;
    float eyeRenderScale = 1.0f; // Retained by recovery recipe, not quality toggles.
    DojoPresentationGenerationConfig generation = [] {
        DojoPresentationGenerationConfig value;
        value.graphics = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High);
        value.hudFontPixelHeight = 36.0f;
        return value;
    }();
    // Native mechanism/view features belong to the whole island. Recovery
    // copies this request; same-device quality replacement cannot mutate it.
    // Internal seam only: product selection waits for complete density rendering.
    mgfx::vk::FragmentDensityDeviceRequest fragmentDensityRequest{};
    std::optional<mgfx::vk::XRFixedFoveationRequest> fixedFoveation;
    float displayRefreshRateHz = 0.0f;
    bool adaptiveRefresh = false;
    QuestFoveationMode foveationMode = QuestFoveationMode::Off;
    bool foveationExplicit = false;
    bool liveCaptureActive = false;
    std::string pipelineCachePath{};
};

[[nodiscard]] QuestPresentationRecipe resolveQuestPresentationRecipe(
    QuestPresentationRecipe recipe,
    std::span<const float> supportedRefreshRates = {});

[[nodiscard]] inline float resolveQuestEffectiveRequestedRefreshHz(
    const QuestPresentationRecipe& recipe) noexcept {
    return resolveQuestEffectiveRequestedRefreshHz(
        recipe.displayRefreshRateHz, recipe.generation.roomAssetPath);
}

class QuestPresentationRuntime;

// One host-owned OpenXR frame obligation. The scope is deliberately small and
// move-free so the begin/end pairing stays visually obvious at the call site.
class QuestFrameScope {
public:
    explicit QuestFrameScope(QuestPresentationRuntime& runtime);
    ~QuestFrameScope() = default;

    QuestFrameScope(const QuestFrameScope&) = delete;
    QuestFrameScope& operator=(const QuestFrameScope&) = delete;
    QuestFrameScope(QuestFrameScope&&) = delete;
    QuestFrameScope& operator=(QuestFrameScope&&) = delete;

    [[nodiscard]] bool frameBegun() const noexcept;
    [[nodiscard]] bool shouldRender() const noexcept;
    [[nodiscard]] mgfx::vk::XRFrameReceipt receipt() const noexcept;
    // Close before the host resolves continuation and copy the final native
    // result. The transaction destructor remains an idempotent unwind fallback.
    [[nodiscard]] mgfx::vk::XRFrameReceipt finish() noexcept;

private:
    QuestPresentationRuntime* m_runtime = nullptr;
    mgfx::vk::XRFrameTransaction m_transaction;
};

class QuestPresentationRuntime {
public:
    // On Android these are android_app::activity->vm and ->clazz. They are kept
    // as opaque borrowed pointers here so platform headers do not infect the
    // presentation/runtime boundary.
    QuestPresentationRuntime(void* androidVm, void* androidActivity,
                             QuestPresentationRecipe recipe,
                             std::uint64_t deviceGeneration = 1);
    ~QuestPresentationRuntime();

    QuestPresentationRuntime(const QuestPresentationRuntime&) = delete;
    QuestPresentationRuntime& operator=(const QuestPresentationRuntime&) = delete;
    QuestPresentationRuntime(QuestPresentationRuntime&&) = delete;
    QuestPresentationRuntime& operator=(QuestPresentationRuntime&&) = delete;

    [[nodiscard]] QuestFrameScope beginFrame() { return QuestFrameScope(*this); }

    // The stable host-owned tracking binding targets this adapter for exactly
    // this runtime's lifetime. TrackingPipeline never owns or shuts down the
    // graphics-backed XrSession.
    [[nodiscard]] XRTrackingSource& trackingSource() noexcept { return m_trackingSource; }

    [[nodiscard]] PresentationCaptureStamp captureStamp() const {
        return makePresentationCaptureStamp(m_generation, m_deviceGeneration);
    }

    // One glyph list is shared by both eyes. Fit it to their common output
    // area, never an offscreen HDR extent or an uncommitted scale request.
    [[nodiscard]] VkExtent2D hudOutputExtent() const noexcept {
        if (m_compositor.viewCount() == 0) return {0, 0};
        auto extent = m_compositor.extent(0);
        for (std::uint32_t eye = 1; eye < m_compositor.viewCount(); ++eye) {
            const auto other = m_compositor.extent(eye);
            extent.width = std::min(extent.width, other.width);
            extent.height = std::min(extent.height, other.height);
        }
        return extent;
    }

    [[nodiscard]] std::optional<mgfx::vk::TextHorizontalBounds>
    hudTextHorizontalBounds(std::string_view text) const noexcept {
        return m_generation.hudTextHorizontalBounds(text);
    }

    void setDiagnosticViewTime(double seconds) noexcept { m_compositor.setDiagnosticViewTime(seconds); }
    void setFrameTraceEnabled(bool enabled) noexcept { m_compositor.setFrameTraceEnabled(enabled); }

    [[nodiscard]] const QuestPresentationRecipe& recipe() const noexcept { return m_recipe; }
    [[nodiscard]] mgfx::vk::FrameLoop& frameLoop() noexcept { return m_frameLoop; }
    [[nodiscard]] const mgfx::vk::FrameLoop& frameLoop() const noexcept { return m_frameLoop; }
    [[nodiscard]] DojoSceneAssetStatus sceneAssetStatus() const { return m_generation.sceneAssetStatus(); }
    [[nodiscard]] mgfx::vk::XRDisplayRefreshFacts displayRefreshFacts() const noexcept {
        return m_compositor.displayRefreshFacts();
    }
    // Explicit cold-path metadata snapshot for an operator-selected profile.
    [[nodiscard]] GfxProfileMetadata gfxProfileMetadata() const {
        const auto& properties = m_context.device().properties();
        const auto& graphics = m_generation.config().graphics;
        const auto& style = m_generation.scene().stylePublicationIdentity();
        const auto assets = m_generation.sceneAssetStatus();
        GfxProfileMetadata metadata{
            .platform = m_recipe.automatedTest ? "quest-openxr-synthetic-render-test" : "quest-openxr", .gpu = properties.deviceName,
            .vendorId = properties.vendorID, .deviceId = properties.deviceID,
            .driverVersion = properties.driverVersion, .apiVersion = properties.apiVersion,
            .graphicsProfile = std::string(graphics.profileName()),
            .graphicsDetail = std::string(graphics.detailName()),
            .qualityGeneration = m_generation.qualityGeneration(),
            .styleSha256 = style.sha256, .verifiedTextureBytes = style.verifiedTextureCacheBytes,
            .roomState = dojoRoomAssetStateName(assets.room),
            .saberState = dojoSaberAssetStateName(assets.saber),
            .roomPathFingerprint = assets.roomSourcePathFingerprint,
            .cpuTimingEnabled = mgfx::vk::frameTimingDiagnosticsEnabled(),
            .xrEyeRenderScale = m_recipe.eyeRenderScale,
            .xrViewCount = m_compositor.viewCount(),
        };
        if (const auto fixed = resolveQuestFixedEyeExtent(
                m_recipe.eyeResolution, m_recipe.eyeRenderScale,
                m_recipe.generation.sceneRenderScale)) {
            metadata.xrFixedEyeExtent = VkExtent2D{fixed->width, fixed->height};
        }
        for (std::uint32_t i = 0; i < metadata.xrViewCount && i < metadata.xrEyes.size(); ++i) {
            const auto recommended = m_compositor.recommendedExtent(i);
            const auto allocated = m_compositor.extent(i);
            metadata.xrEyes[i] = {recommended.width, recommended.height,
                                  allocated.width, allocated.height};
        }
        metadata.sceneIdentity = adoptedSceneWorkloadIdentity(
            m_generation.scene().sceneAdoptionFacts(), graphics.scene.astraBudget);
        metadata.presentationPlan = m_generation.presentationPathPlan();
        metadata.room01sRenderRecipe = graphics.room01sRecipe;
        metadata.room01sVisualRecipe = m_generation.room01sVisualStamp(m_deviceGeneration);
        metadata.xrFragmentDensityBackend =
            m_context.device().fragmentDensityDevicePlan().backend;
        metadata.xrFixedFoveation = m_compositor.fixedFoveationState();
        const auto refresh = displayRefreshFacts();
        if (refresh.requestedHz != 0.0f) metadata.xrDisplayRefresh = refresh;
        return metadata;
    }

    [[nodiscard]] std::uint64_t qualityGeneration() const noexcept {
        return m_generation.qualityGeneration();
    }
    [[nodiscard]] mgfx::DrawCommandCounts meshDrawCommandCounts() const noexcept {
        return m_generation.meshDrawCommandCounts();
    }
    [[nodiscard]] GraphicsQualityTransitionReceipt transitionGraphicsQuality(
        ResolvedGraphicsQuality requested);
    [[nodiscard]] bool retired() const noexcept { return m_retired; }

    [[nodiscard]] PresentationGeneration generation() const noexcept {
        return {m_deviceGeneration, 0,
                m_frameLoop.presentationSurfaceState().generation};
    }

    [[nodiscard]] mgfx::vk::XRFrameReceipt xrFrameReceipt() const noexcept {
        return m_compositor.frameReceipt();
    }

    // Physical feedback is a transient projection of already-completed
    // gameplay cues. XRSwapchain remains the OpenXR action/session owner.
    void applyHaptic(bool leftHand, float amplitude, float durationSeconds,
                     float frequency = 0.0f) {
        if (m_retired) return;
        m_compositor.applyHaptic(leftHand, amplitude, durationSeconds, frequency);
    }

    // Explicit retirement keeps device-backed work from escaping the lifetime
    // of the Android/OpenXR host that owns this island. The host records the result
    // before destruction; the destructor call is only an idempotent safety net.
    [[nodiscard]] VkResult retire() noexcept;

    template <typename ComposeFn>
    [[nodiscard]] FrameReceipt renderFrame(
        const mgfx::Camera& camera, float simulationTime, ComposeFn&& compose,
        const mgfx::math::mat4& worldFromAuthored = mgfx::math::mat4(1.0f)) {
        if (m_retired) {
            throw std::logic_error("cannot render through a retired Quest presentation runtime");
        }
        const PresentationGeneration beginGeneration = generation();
        const mgfx::vk::FrameOutcome outcome =
            m_generation.render(camera, simulationTime, std::forward<ComposeFn>(compose),
                                worldFromAuthored);
        return makeFrameReceipt(
            m_frameLoop, outcome, beginGeneration, generation());
    }

private:
    friend class QuestFrameScope;

    // Declaration order is the lifetime diagram. Reverse destruction yields:
    // tracking adapter -> generation(scene -> engine) -> frame loop -> Context/XR session.
    QuestPresentationRecipe m_recipe;
    const std::uint64_t m_deviceGeneration;
    bool m_retired = false;
    VkResult m_retirementResult = VK_SUCCESS;
    mgfx::vk::Context m_context;
    mgfx::vk::XRSwapchain& m_compositor;
    mgfx::vk::FrameLoop m_frameLoop;
    DojoPresentationGenerationOwner m_generation;
    MgfxXRTrackingSource m_trackingSource;
};

}  // namespace mdojo
