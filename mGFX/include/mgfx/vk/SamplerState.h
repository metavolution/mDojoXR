#pragma once

// Scalar create-info facts retained only after successful sampler creation.
// No native handle, extension-chain pointer or requested quality-tier inference.
#include <cmath>
#include <compare>
#include <vulkan/vulkan.h>

namespace mgfx::vk {

struct SamplerState {
    VkSamplerCreateFlags flags = 0;
    VkFilter magFilter = VK_FILTER_NEAREST;
    VkFilter minFilter = VK_FILTER_NEAREST;
    VkSamplerMipmapMode mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    VkSamplerAddressMode addressU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    VkSamplerAddressMode addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    VkSamplerAddressMode addressW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    float mipLodBias = 0.0f;
    bool anisotropyEnabled = false;
    float maxAnisotropy = 1.0f;
    bool compareEnabled = false;
    VkCompareOp compareOp = VK_COMPARE_OP_NEVER;
    float minLod = 0.0f;
    float maxLod = 0.0f;
    VkBorderColor borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    bool unnormalizedCoordinates = false;

    [[nodiscard]] bool valid() const noexcept {
        return std::isfinite(mipLodBias) && std::isfinite(maxAnisotropy) &&
            std::isfinite(minLod) && std::isfinite(maxLod) && minLod <= maxLod &&
            maxAnisotropy >= 1.0f;
    }
    bool operator==(const SamplerState&) const = default;
    auto operator<=>(const SamplerState&) const = default;
};

} // namespace mgfx::vk
