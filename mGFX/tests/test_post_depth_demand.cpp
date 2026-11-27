#include "CompositeSceneTargetPolicy.h"
#include "PostDepthDemand.h"

#include <cstdint>
#include <limits>

using namespace mgfx;

static FrameImageTarget target(std::uintptr_t value) {
    return {reinterpret_cast<VkImage>(value), reinterpret_cast<VkImageView>(value + 16)};
}

int main() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    if (postDepthDemand(false, 0.0f, 0.0f) ||
        postDepthDemand(false, -1.0f, nan) || postDepthDemand(false, inf, -inf)) return 1;
    if (!postDepthDemand(false, 0.01f, 0.0f) ||
        !postDepthDemand(false, 0.0f, 2.0f) ||
        !postDepthDemand(true, 0.0f, 0.0f)) return 2;

    // A later setter value cannot change the already-frozen plan or its view.
    float rain = 0.5f;
    FrameRenderPlan plan{};
    plan.postNeedsDepth = postDepthDemand(false, rain, 0.0f);
    rain = 0.0f;
    FrameSceneTargets view{};
    view.key = {1, 1};
    view.color = target(1);
    view.depth = target(2);
    view.postReadsDepth = plan.postNeedsDepth;
    if (!view.postReadsDepth || !compositeSceneTargetsPresent(view, {1, 1}, plan) ||
        compositeSceneTargetsPresent(view, {1, 0}, plan)) return 3;

    view.samples = VK_SAMPLE_COUNT_4_BIT;
    view.colorResolve = target(3);
    if (compositeSceneTargetsPresent(view, {1, 1}, plan)) return 4;
    return 0;
}
