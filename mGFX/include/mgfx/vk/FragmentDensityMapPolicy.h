#pragma once

#include "mgfx/vk/FragmentDensityMapCapabilities.h"

#include <cstdint>
#include <optional>
#include <stdexcept>

namespace mgfx::vk {

// Cold native-creation intent, not a quality setting or an active XR profile.
// Existing retains the renderer's established optional attachment-VRS policy.
enum class FragmentDensityBackend : std::uint8_t { Existing, FragmentDensityMap };

[[nodiscard]] constexpr const char* fragmentDensityBackendName(FragmentDensityBackend backend) noexcept {
    switch (backend) {
    case FragmentDensityBackend::Existing: return "existing";
    case FragmentDensityBackend::FragmentDensityMap: return "fragment-density-map";
    }
    return "unknown";
}

struct FragmentDensityDeviceRequest {
    FragmentDensityBackend backend = FragmentDensityBackend::Existing;
    // Required Vulkan feature bits for the eventual image/view contract.
    // These are independent of an XR profile's dynamic foveation setting.
    bool dynamicMapViews = false;
    bool nonSubsampledImages = false;
    bool deferredMapViews = false;
};

struct FragmentDensityDevicePlan {
    FragmentDensityBackend backend = FragmentDensityBackend::Existing;
    bool attachmentShadingRate = false;
    bool fragmentDensityMap = false;
    bool dynamicMapViews = false;
    bool nonSubsampledImages = false;
    bool deferredMapViews = false;

    bool operator==(const FragmentDensityDevicePlan&) const = default;
};

enum class FragmentDensityUnavailableReason : std::uint8_t {
    None,
    InvalidRequest,
    XRRequired,
    XRUnavailable,
    XRFamilyMissing,
    XRInstanceCreationFailed,
    XRSystemUnavailable,
    RuntimeGpuMismatch,
    CapabilitiesUnqueried,
    DensityFeatureMissing,
    MapFormatUnsupported,
    MapImageUnsupported,
    InvalidMapLimits,
    RequiredFeatureMissing,
    ShadingRateDeviceConflict,
    FoveationResourcesUnavailable,
    DensityRenderPathIncomplete,
};

// Capability/configuration failure remains distinct from VulkanError (including
// device loss). Preserve native XR results when the failing stage supplies one.
class FragmentDensityUnavailable final : public std::runtime_error {
public:
    FragmentDensityUnavailable(FragmentDensityUnavailableReason reason,
                               const char* message,
                               std::optional<std::int64_t> nativeResult = {})
        : std::runtime_error(message), m_reason(reason), m_nativeResult(nativeResult) {}

    [[nodiscard]] FragmentDensityUnavailableReason reason() const noexcept { return m_reason; }
    [[nodiscard]] std::optional<std::int64_t> nativeResult() const noexcept { return m_nativeResult; }

private:
    FragmentDensityUnavailableReason m_reason;
    std::optional<std::int64_t> m_nativeResult;
};

[[nodiscard]] inline bool validFragmentDensityRequest(
    const FragmentDensityDeviceRequest& request) noexcept {
    switch (request.backend) {
    case FragmentDensityBackend::Existing:
        return !request.dynamicMapViews && !request.nonSubsampledImages && !request.deferredMapViews;
    case FragmentDensityBackend::FragmentDensityMap:
        return true;
    }
    return false;
}

struct FragmentDensityDeviceResolution {
    FragmentDensityDevicePlan plan{};
    FragmentDensityUnavailableReason unavailable = FragmentDensityUnavailableReason::None;
    [[nodiscard]] bool available() const noexcept {
        return unavailable == FragmentDensityUnavailableReason::None;
    }
};

// Physical admission only. A successful plan grants no permission to bind a
// density attachment: complete map/target/pipeline generation admission follows.
[[nodiscard]] inline FragmentDensityDeviceResolution resolveFragmentDensityDevicePlan(
    const FragmentDensityDeviceRequest& request,
    const FragmentDensityMapCapabilities& caps,
    bool attachmentShadingRateSupported) noexcept {
    using Reason = FragmentDensityUnavailableReason;
    const auto reject = [](Reason reason) {
        return FragmentDensityDeviceResolution{.unavailable = reason};
    };
    if (!validFragmentDensityRequest(request)) return reject(Reason::InvalidRequest);
    if (request.backend == FragmentDensityBackend::Existing) {
        return {.plan = {.attachmentShadingRate = attachmentShadingRateSupported}};
    }
    if (!caps.queried) return reject(Reason::CapabilitiesUnqueried);
    if (!caps.extension || !caps.fragmentDensityMap) return reject(Reason::DensityFeatureMissing);
    if ((caps.mapOptimalTilingFeatures & VK_FORMAT_FEATURE_FRAGMENT_DENSITY_MAP_BIT_EXT) == 0) {
        return reject(Reason::MapFormatUnsupported);
    }
    if (caps.mapImageQueryResult != VK_SUCCESS ||
        (caps.mapImageSampleCounts & VK_SAMPLE_COUNT_1_BIT) == 0) {
        return reject(Reason::MapImageUnsupported);
    }
    if (caps.minTexelSize.width == 0 || caps.minTexelSize.height == 0 ||
        caps.maxTexelSize.width < caps.minTexelSize.width ||
        caps.maxTexelSize.height < caps.minTexelSize.height ||
        caps.maxMapImageExtent.width == 0 || caps.maxMapImageExtent.height == 0 ||
        caps.maxMapImageArrayLayers == 0) {
        return reject(Reason::InvalidMapLimits);
    }
    if ((request.dynamicMapViews && !caps.dynamic) ||
        (request.nonSubsampledImages && !caps.nonSubsampledImages) ||
        (request.deferredMapViews && (!caps.extension2 || !caps.deferred))) {
        return reject(Reason::RequiredFeatureMissing);
    }
    return {.plan = {
        .backend = FragmentDensityBackend::FragmentDensityMap,
        .attachmentShadingRate = false,
        .fragmentDensityMap = true,
        .dynamicMapViews = request.dynamicMapViews,
        .nonSubsampledImages = request.nonSubsampledImages,
        .deferredMapViews = request.deferredMapViews,
    }};
}

// Successfully enabled instance family; separate from runtime advertisement.
// Neither value means that a foveation profile or density map is active.
struct XRFixedFoveationEnablement {
    bool familyEnabled = false;
    bool vulkanSwapchainCreateInfoEnabled = false;
};

// Renderer/quality admission reads successful enablement, never advertisement.
// A conflicting request needs another device/island; it cannot be normalized
// to "full-rate" on a device whose density mechanism may later remain active.
[[nodiscard]] inline bool fragmentDensityConflictsWithShadingRate(
    const FragmentDensityDevicePlan& enabled, bool attachmentShadingRateRequested) noexcept {
    return enabled.fragmentDensityMap && attachmentShadingRateRequested;
}

} // namespace mgfx::vk
