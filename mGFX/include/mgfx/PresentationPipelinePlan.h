#pragma once

#include <stdexcept>
#include <vulkan/vulkan.h>

#include "mgfx/PresentationPathPolicy.h"

namespace mgfx {

// Compatibility with an already accepted rendering scope. No native handles,
// resources or feature admission live in this copied construction value.
struct RasterPipelineAttachments {
    VkFormat colorFormat = VK_FORMAT_UNDEFINED;
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    bool fragmentDensityMap = false;
    std::uint32_t viewMask = 0;
    friend constexpr bool operator==(const RasterPipelineAttachments&,
                                     const RasterPipelineAttachments&) = default;
};

struct PresentationPipelinePlan {
    RasterPipelineAttachments scene;
    RasterPipelineAttachments text;
    bool directOutput = false;
    RasterPipelineAttachments translucent;
};

[[nodiscard]] constexpr bool directPresentationColorFormat(VkFormat format) noexcept {
    return format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_B8G8R8A8_SRGB;
}

[[nodiscard]] inline PresentationPipelinePlan resolvePresentationPipelinePlan(
        const PresentationPathPlan& path, VkFormat hdrColor,
        VkFormat outputColor, VkFormat depth, bool fragmentDensityMap = false,
        std::uint32_t directViewMask = 0) {
    if (path.compositeRenderMode != CompositeRenderMode::Uniform &&
        path.compositeRenderMode != CompositeRenderMode::OpaqueMsaa)
        throw std::invalid_argument("presentation pipelines require a valid composite render mode");
    const bool singleSampleTranslucency = path.compositeRenderMode == CompositeRenderMode::OpaqueMsaa;
    if (outputColor == VK_FORMAT_UNDEFINED || depth == VK_FORMAT_UNDEFINED ||
        !isValidMsaaSampleCount(path.samples)) {
        throw std::invalid_argument("presentation pipelines require concrete formats and samples");
    }
    if (path.directForward()) {
        if (singleSampleTranslucency)
            throw std::invalid_argument("single-sample translucency requires four-sample composite presentation");
        if (!directPresentationColorFormat(outputColor)) {
            throw std::invalid_argument("direct presentation pipelines require an sRGB output");
        }
        if (directViewMask != 0 && directViewMask != 0x3u) {
            throw std::invalid_argument("direct presentation multiview requires viewMask 0 or 0x3");
        }
        const RasterPipelineAttachments scope{
            outputColor, depth, static_cast<VkSampleCountFlagBits>(path.samples),
            fragmentDensityMap, directViewMask};
        return {scope, scope, true, scope};
    }
    if (path.path != PresentationPath::HdrComposite ||
        (path.samples != 1 && path.samples != 4) ||
        hdrColor == VK_FORMAT_UNDEFINED || fragmentDensityMap ||
        (singleSampleTranslucency && path.samples != 4)) {
        throw std::invalid_argument("composite presentation pipelines require HDR with 1 or 4 samples");
    }
    const RasterPipelineAttachments scene{hdrColor,depth,static_cast<VkSampleCountFlagBits>(path.samples)};
    RasterPipelineAttachments translucent=scene;
    if (singleSampleTranslucency) translucent.samples=VK_SAMPLE_COUNT_1_BIT;
    return {scene,{outputColor,VK_FORMAT_UNDEFINED,VK_SAMPLE_COUNT_1_BIT},false,translucent};
}

} // namespace mgfx
