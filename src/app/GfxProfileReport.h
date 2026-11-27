#pragma once

#include <string>
#include <array>
#include <optional>
#include <vulkan/vulkan.h>

#include "app/GfxProfile.h"
#include "app/GfxProfileSeries.h"
#include "app/SceneWorkloadIdentity.h"
#include "app/Room01sRenderRecipe.h"
#include "render/Room01sVisualIdentity.h"
#include "mgfx/PresentationPathPolicy.h"
#include "mgfx/vk/FragmentDensityMapPolicy.h"
#include "mgfx/vk/XRFixedFoveation.h"
#include "mgfx/vk/XRDisplayRefresh.h"

namespace mdojo {

struct GfxProfileEyeExtent {
    std::uint32_t recommendedWidth = 0, recommendedHeight = 0;
    std::uint32_t width = 0, height = 0;
};

// Startup copy of native/content facts; no renderer borrowing at publication.
struct GfxProfileMetadata {
    std::string platform;
    std::string gpu;
    std::uint32_t vendorId = 0, deviceId = 0, driverVersion = 0, apiVersion = 0;
    std::string graphicsProfile, graphicsDetail;
    std::uint64_t qualityGeneration = 0;
    std::string styleSha256;
    std::uint64_t verifiedTextureBytes = 0;
    std::string roomState, saberState;
    std::uint64_t roomPathFingerprint = 0;
    std::uint32_t desktopPresentMode = UINT32_MAX; // OpenXR has no WSI present mode.
    bool cpuTimingEnabled = false;
    float xrEyeRenderScale = 1.0f;
    std::optional<VkExtent2D> xrFixedEyeExtent; // Value-only request; actual dimensions remain per eye.
    std::uint32_t xrViewCount = 0; // Zero means no XR allocation metadata, e.g. desktop WSI.
    std::array<GfxProfileEyeExtent, 2> xrEyes{};
    std::string automationRunToken; // Diagnostic launch only; not a workload/comparison axis.
    std::string desktopWorkloadControl; // Optional desktop scripted sequence provenance.
    SceneWorkloadIdentity sceneIdentity; // Known built-in room and resolved procedural demand.
    std::optional<mgfx::PresentationPathPlan> presentationPlan; // Copied accepted Engine recipe.
    std::optional<Room01sRenderRecipe> room01sRenderRecipe; // Unknown for older metadata producers.
    std::optional<Room01sVisualStamp> room01sVisualRecipe; // Cold adopted-resource facts, bound to renderer/device.
    mgfx::vk::FragmentDensityBackend xrFragmentDensityBackend =
        mgfx::vk::FragmentDensityBackend::Existing;
    std::optional<mgfx::vk::XRFixedFoveationState> xrFixedFoveation; // Present only when XR_FB_foveation is active.
    std::optional<mgfx::vk::XRDisplayRefreshFacts> xrDisplayRefresh; // Observed snapshot for explicit request only.
};

[[nodiscard]] std::string makeGfxProfileReport(
    const GfxProfileWindow& window, const GfxProfileMetadata& metadata,
    const GfxProfileSeries* series = nullptr);

// Cold startup/one-shot terminal IO. All exceptions are diagnostic failures;
// publication cannot determine gameplay/session termination or recorder health.
[[nodiscard]] bool publishGfxProfileReport(
    const std::string& path, const GfxProfileWindow& window,
    const GfxProfileMetadata& metadata, const GfxProfileSeries* series = nullptr) noexcept;

// At most one terminal write; a failed write is not retried every frame.
inline void publishTerminalGfxProfileReport(
    const std::string& path, const GfxProfileWindow& window,
    const GfxProfileMetadata& metadata, bool& attempted, bool& published,
    const GfxProfileSeries* series = nullptr) noexcept {
    if (!window.terminal() || attempted || (series && series->enabled() && !series->terminal())) return;
    attempted = true;
    published = publishGfxProfileReport(path, window, metadata, series);
}

} // namespace mdojo
