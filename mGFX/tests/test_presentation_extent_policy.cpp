#include "mgfx/PresentationExtentPolicy.h"

#include <cassert>

int main() {
    using namespace mgfx;

    {
        PresentationExtentRequest request{};
        request.layout = PresentationLayout::DesktopMono;
        request.surfaceExtent = {2560, 1440};
        request.sceneRenderScale = 0.75f;
        const auto plan = resolvePresentationExtentPlan(request);
        assert(plan.valid());
        assert(plan.viewCount == 1);
        assert((plan.outputExtents[0] == PresentationExtent{2560, 1440}));
        assert((plan.sceneExtents[0] == PresentationExtent{1920, 1080}));
    }

    {
        PresentationExtentRequest request{};
        request.layout = PresentationLayout::DesktopSideBySide;
        request.surfaceExtent = {2560, 1440};
        const auto plan = resolvePresentationExtentPlan(request);
        assert(plan.valid());
        assert(plan.viewCount == 2);
        assert((plan.outputExtents[0] == PresentationExtent{1280, 1440}));
        assert((plan.outputExtents[1] == PresentationExtent{1280, 1440}));
        assert((plan.sceneExtents[0] == PresentationExtent{1280, 1440}));
        assert((plan.sceneExtents[1] == PresentationExtent{1280, 1440}));
    }

    {
        PresentationExtentRequest request{};
        request.layout = PresentationLayout::DesktopSideBySide;
        request.surfaceExtent = {2559, 1440};
        request.sceneRenderScale = 0.5f;
        const auto plan = resolvePresentationExtentPlan(request);
        assert(plan.valid());
        assert((plan.outputExtents[0] == PresentationExtent{1279, 1440}));
        assert((plan.outputExtents[1] == PresentationExtent{1280, 1440}));
        // Each eye keeps its own raster grid.  The two outputs happen to round
        // to the same width at 0.5 here, but no common-size assumption exists.
        assert((plan.sceneExtents[0] == PresentationExtent{640, 720}));
        assert((plan.sceneExtents[1] == PresentationExtent{640, 720}));
    }

    {
        PresentationExtentRequest request{};
        request.layout = PresentationLayout::XR;
        request.viewCount = 2;
        request.nativeViewExtents[0] = {1832, 1920};
        request.nativeViewExtents[1] = {1832, 1920};
        request.sceneRenderScale = 0.8f;
        const auto plan = resolvePresentationExtentPlan(request);
        assert(plan.valid());
        assert((plan.outputExtents[0] == PresentationExtent{1832, 1920}));
        assert((plan.sceneExtents[0] == PresentationExtent{1466, 1536}));
        assert((plan.sceneExtents[1] == PresentationExtent{1466, 1536}));
    }

    {
        PresentationExtentRequest request{};
        request.layout = PresentationLayout::XR;
        request.viewCount = 2;
        request.nativeViewExtents[0] = {1832, 1920};
        request.nativeViewExtents[1] = {1600, 1600};
        const auto plan = resolvePresentationExtentPlan(request);
        assert(plan.valid());
        assert((plan.sceneExtents[0] == PresentationExtent{1832, 1920}));
        assert((plan.sceneExtents[1] == PresentationExtent{1600, 1600}));
    }

    {
        PresentationExtentRequest request{};
        request.layout = PresentationLayout::DesktopMono;
        request.surfaceExtent = {1920, 1080};
        request.sceneRenderScale = 1.25f;
        const auto plan = resolvePresentationExtentPlan(request);
        assert(!plan.valid());
        assert(plan.error == PresentationExtentError::InvalidRenderScale);
    }

    return 0;
}
