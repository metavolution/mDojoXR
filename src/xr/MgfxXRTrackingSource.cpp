#include "xr/MgfxXRTrackingSource.h"

#include "mgfx/vk/XRSwapchain.h"

namespace mdojo {

OpenXRSampleResult MgfxXRTrackingSource::sample(XRSample& out) {
    out = {};
    mgfx::vk::XRTrackingSample source{};
    const auto result = m_swapchain.sampleTracking(source);
    if (result.sampled()) out = translateMgfxXRTrackingSample(source);
    return translateMgfxXRTrackingResult(result);
}

std::uint64_t MgfxXRTrackingSource::continuityGeneration() const noexcept {
    return m_swapchain.trackingContinuityGeneration();
}

}  // namespace mdojo
