#include <iostream>

#include "mgfx/PresentationPathPolicy.h"

namespace {

int g_failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::cerr << "presentation path policy: " << what << "\n";
        ++g_failures;
    }
}

mgfx::RenderQuality directBasic() {
    mgfx::RenderQuality q = mgfx::RenderQuality::basic();
    q.presentationPath = mgfx::PresentationPath::DirectForward;
    q.directForwardSamples = 4;
    return q;
}

mgfx::PresentationPathSupport makeDirectSupport(std::uint32_t sampleMask) {
    mgfx::PresentationPathSupport support{};
    support.colorSampleMask = sampleMask;
    support.depthSampleMask = sampleMask;
    support.directGraphAvailable = true;
    support.stage1Lighting = true;
    support.srgbColorAttachment = true;
    support.outputLayout = mgfx::PresentationOutputLayout::IndependentXrViews;
    return support;
}

}  // namespace

int main() {
    using mgfx::DirectForwardBlocker;
    using mgfx::PresentationPath;

    // Defaults never change the established graph.
    for (const auto& q : {mgfx::RenderQuality::basic(), mgfx::RenderQuality::standard(),
                          mgfx::RenderQuality::ultra()}) {
        const auto plan = mgfx::resolvePresentationPathPlan(q, makeDirectSupport(0x7u));
        expect(plan.path == PresentationPath::HdrComposite && !plan.downgraded &&
                   plan.samples == 1u,
               "default presets must resolve to HdrComposite without downgrade");
    }

    // Missing direct graph blocks admission cleanly.
    {
        const auto plan = mgfx::resolvePresentationPathPlan(directBasic());
        expect(plan.downgraded && !plan.directForward() &&
                   plan.blocker == DirectForwardBlocker::GraphUnavailable,
               "default unavailable support must block direct");
    }

    // Admission with no blockers.
    {
        const auto plan = mgfx::resolvePresentationPathPlan(directBasic(), makeDirectSupport(0x7u));
        expect(plan.directForward() && plan.samples == 4u && !plan.downgraded &&
                   !plan.sampleCountReduced,
               "clean direct request must be admitted at requested samples");
    }

    // Each feature blocker downgrades the whole renderer.
    const auto fullSupport = makeDirectSupport(0x7u);
    {
        auto q = directBasic(); q.bloomEnabled = true;
        expect(mgfx::resolvePresentationPathPlan(q, fullSupport).blocker ==
                   DirectForwardBlocker::Bloom,
               "bloom blocks direct");
    }
    {
        auto q = directBasic(); q.antialiasingTAA = true;
        expect(mgfx::resolvePresentationPathPlan(q, fullSupport).blocker ==
                   DirectForwardBlocker::TemporalOrMotion, "TAA blocks direct");
    }
    {
        auto q = directBasic(); q.motionBlurEnabled = true;
        expect(mgfx::resolvePresentationPathPlan(q, fullSupport).blocker ==
                   DirectForwardBlocker::TemporalOrMotion, "motion blur blocks direct");
    }
    {
        auto q = directBasic(); q.ambientOcclusionEnabled = true;
        expect(mgfx::resolvePresentationPathPlan(q, fullSupport).blocker ==
                   DirectForwardBlocker::ScreenSpaceLighting, "AO blocks direct");
    }
    {
        auto q = directBasic(); q.screenSpaceReflectionsEnabled = true;
        const auto plan = mgfx::resolvePresentationPathPlan(q, fullSupport);
        expect(plan.downgraded && !plan.directForward(), "SSR blocks direct");
    }
    {
        auto q = directBasic(); q.depthOfFieldEnabled = true;
        expect(mgfx::resolvePresentationPathPlan(q, fullSupport).blocker ==
                   DirectForwardBlocker::ScreenSpaceLighting, "DOF blocks direct");
    }

    // Sample-count handling.
    {
        auto q = directBasic(); q.directForwardSamples = 3;
        expect(mgfx::resolvePresentationPathPlan(q, fullSupport).blocker ==
                   DirectForwardBlocker::SampleCount,
               "invalid sample count blocks direct");
    }
    {
        // Device supports 1x and 2x: 4x direct reduces to 2x direct without downgrade.
        const auto plan = mgfx::resolvePresentationPathPlan(directBasic(), makeDirectSupport(0x3u));
        expect(plan.directForward() && !plan.downgraded && plan.sampleCountReduced &&
                   plan.samples == 2u,
               "missing 4x on 2x-capable device reduces to 2x direct");
    }
    {
        // Device supports only 1x: 4x direct must downgrade instead of dropping to 1x.
        const auto plan = mgfx::resolvePresentationPathPlan(directBasic(), makeDirectSupport(0x1u));
        expect(plan.downgraded && plan.blocker == DirectForwardBlocker::SampleCount &&
                   plan.path == PresentationPath::HdrComposite,
               "1x-only sample support falls back to composite");
    }
    {
        auto q = directBasic(); q.directForwardSamples = 2;
        const auto plan = mgfx::resolvePresentationPathPlan(q, makeDirectSupport(0x3u));
        expect(plan.directForward() && !plan.downgraded && !plan.sampleCountReduced &&
                   plan.samples == 2u,
               "supported 2x sample count is admitted");
    }

    // Parsing helpers.
    {
        PresentationPath p{};
        expect(mgfx::parsePresentationPath("direct", p) && p == PresentationPath::DirectForward,
               "parse direct");
        expect(mgfx::parsePresentationPath("composite", p) && p == PresentationPath::HdrComposite,
               "parse composite");
        expect(!mgfx::parsePresentationPath("bogus", p), "reject bogus path name");
    }

    if (g_failures != 0) return 1;
    std::cout << "presentation path policy contract OK\n";
    return 0;
}
