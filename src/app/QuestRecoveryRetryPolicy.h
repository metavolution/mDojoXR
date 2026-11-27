#pragma once

#include <cstdint>
#include <vulkan/vulkan.h>

#ifdef MGFX_ENABLE_XR
#include <openxr/openxr.h>
#endif

#include "mgfx/vk/FragmentDensityMapPolicy.h"
#include "mgfx/vk/XRFrameReceipt.h"

namespace mdojo {

// An acquired eye that never became wait-ready cannot be released/reused.
// Retire its presentation island after the completed durable step, then rebuild
// from the frozen recipe. Other XR failures retain their normal fatal path.
[[nodiscard]] constexpr bool questImageWaitNeedsReconstruction(
    const mgfx::vk::XRFrameReceipt& receipt) noexcept {
    constexpr std::int32_t kTimeoutExpired = 1;
#ifdef MGFX_ENABLE_XR
    static_assert(kTimeoutExpired == XR_TIMEOUT_EXPIRED);
#endif
    return receipt.failed() && receipt.failureStage == mgfx::vk::XRFrameStage::WaitImage &&
           receipt.nativeResult == kTimeoutExpired;
}

// Reconstruction repeats one frozen recipe. Unsupported requirements cannot
// become valid by allocating the same island again. This is a conservative
// rejection filter: unclassified/native availability failures keep the existing
// bounded retry policy, including device loss and allocation pressure.
[[nodiscard]] constexpr bool questReconstructionMayRetry(VkResult result) noexcept {
    switch (result) {
        case VK_ERROR_INCOMPATIBLE_DRIVER:
        case VK_ERROR_LAYER_NOT_PRESENT:
        case VK_ERROR_EXTENSION_NOT_PRESENT:
        case VK_ERROR_FEATURE_NOT_PRESENT:
        case VK_ERROR_FORMAT_NOT_SUPPORTED:
            return false;
        default:
            return true;
    }
}

[[nodiscard]] constexpr bool questReconstructionMayRetry(
    mgfx::vk::FragmentDensityUnavailableReason reason) noexcept {
    using Reason = mgfx::vk::FragmentDensityUnavailableReason;
    switch (reason) {
        case Reason::InvalidRequest:
        case Reason::XRRequired:
        case Reason::XRFamilyMissing:
        case Reason::RuntimeGpuMismatch:
        case Reason::DensityFeatureMissing:
        case Reason::MapFormatUnsupported:
        case Reason::InvalidMapLimits:
        case Reason::RequiredFeatureMissing:
        case Reason::ShadingRateDeviceConflict:
        case Reason::DensityRenderPathIncomplete:
            return false;
        default:
            // XR creation/system/profile failures may be temporary. Likewise,
            // an image-support query can fail from native allocation pressure;
            // its coarse MapImageUnsupported reason alone is not permanent.
            return true;
    }
}

// OpenXR and Vulkan results have overlapping integer values. Use a distinct
// entry point rather than casting the copied XR code into the Vulkan policy.
[[nodiscard]] constexpr bool questOpenXRReconstructionMayRetry(
    std::int32_t result) noexcept {
#ifdef MGFX_ENABLE_XR
    switch (result) {
        case XR_ERROR_VALIDATION_FAILURE:
        case XR_ERROR_API_VERSION_UNSUPPORTED:
        case XR_ERROR_FUNCTION_UNSUPPORTED:
        case XR_ERROR_FEATURE_UNSUPPORTED:
        case XR_ERROR_EXTENSION_NOT_PRESENT:
        case XR_ERROR_PATH_FORMAT_INVALID:
        case XR_ERROR_PATH_UNSUPPORTED:
        case XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED:
        case XR_ERROR_ACTION_TYPE_MISMATCH:
        case XR_ERROR_REFERENCE_SPACE_UNSUPPORTED:
        case XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED:
            return false;
        default:
            // Runtime/session loss, memory pressure and unknown codes retain
            // the existing bounded retry budget for a fresh native island.
            return true;
    }
#else
    // No native XR construction exists in this configuration. Keep copied
    // diagnostic values usable without introducing an OpenXR SDK dependency.
    (void)result;
    return true;
#endif
}

}  // namespace mdojo
