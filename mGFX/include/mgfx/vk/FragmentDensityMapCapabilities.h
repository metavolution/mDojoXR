#pragma once

#include <cstdint>
#include <vulkan/vulkan.h>

namespace mgfx::vk {

// Copied cold discovery values, with no native handles or borrowed pNext chains.
// Advertisement is not logical-device/instance enablement, an active density
// attachment, or proof of a complete MSAA/resolve/capture path.
struct XRFixedFoveationExtensions {
    bool queried = false; // XR-disabled/unqueried is distinct from known absence.
    bool swapchainUpdateState = false;
    bool foveation = false;
    bool configuration = false;
    bool vulkanImages = false;
    bool vulkanSwapchainCreateInfo = false;

    [[nodiscard]] constexpr bool advertisesFixedVulkanFamily() const noexcept {
        return queried && swapchainUpdateState && foveation && configuration && vulkanImages;
    }
};

struct FragmentDensityMapCapabilities {
    bool queried = false;
    bool extension = false;
    bool extension2 = false;
    bool fragmentDensityMap = false;
    bool dynamic = false;
    bool nonSubsampledImages = false;
    bool deferred = false;
    VkExtent2D minTexelSize{0, 0};
    VkExtent2D maxTexelSize{0, 0};
    bool additionalInvocations = false;
    bool subsampledLoads = false;
    bool coarseReconstructionEarlyAccess = false;
    std::uint32_t maxSubsampledArrayLayers = 0;
    std::uint32_t maxSubsampledSamplers = 0;

    // Only the ordinary optimal-tiling R8G8_UNORM density-map image tuple.
    // Map dimensions/layers still come from each corresponding XR color image.
    VkFormatFeatureFlags mapOptimalTilingFeatures = 0;
    VkResult mapImageQueryResult = VK_NOT_READY; // Not attempted != unsupported.
    VkExtent2D maxMapImageExtent{0, 0};
    std::uint32_t maxMapImageArrayLayers = 0;
    VkSampleCountFlags mapImageSampleCounts = 0;
};

} // namespace mgfx::vk
