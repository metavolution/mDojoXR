#include <iostream>

#include "mgfx/PostProcessOwnership.h"

namespace {

bool expect(const mgfx::RenderQuality& quality, bool taa, bool bloom) {
    const mgfx::PostProcessOwnershipPlan plan = mgfx::resolvePostProcessOwnership(quality);
    return plan.taaPass == taa && plan.bloomPass == bloom && !plan.motionBlurPass;
}

}  // namespace

int main() {
    if (!expect(mgfx::RenderQuality::basic(), false, false) ||
        !expect(mgfx::RenderQuality::mobile(), false, false) ||
        !expect(mgfx::RenderQuality::standard(), false, true) ||
        !expect(mgfx::RenderQuality::high(), false, true) ||
        !expect(mgfx::RenderQuality::ultra(), false, true)) {
        std::cerr << "desktop tier post-process ownership mismatch\n";
        return 1;
    }

    const auto basic = mgfx::RenderQuality::basic();
    const auto mobile = mgfx::RenderQuality::mobile();
    const auto standard = mgfx::RenderQuality::standard();
    const auto high = mgfx::RenderQuality::high();
    const auto ultra = mgfx::RenderQuality::ultra();
    if (basic.antialiasingFXAA || !mobile.antialiasingFXAA ||
        standard.antialiasingFXAA || high.antialiasingFXAA || !ultra.antialiasingFXAA ||
        basic.antialiasingTAA || mobile.antialiasingTAA || standard.antialiasingTAA ||
        high.antialiasingTAA || ultra.antialiasingTAA) {
        std::cerr << "quality preset antialiasing policy mismatch\n";
        return 1;
    }

    // This pure plan describes a request; runtime owners must still reject TAA.
    mgfx::RenderQuality taa = mgfx::RenderQuality::standard();
    taa.antialiasingTAA = true;
    if (!expect(taa, true, true)) {
        std::cerr << "TAA ownership was not selected\n";
        return 1;
    }

    mgfx::RenderQuality requestedMotionBlur = mgfx::RenderQuality::high();
    requestedMotionBlur.motionBlurEnabled = true;
    if (!expect(requestedMotionBlur, false, true)) {
        std::cerr << "motion-blur quarantine was bypassed\n";
        return 1;
    }
    return 0;
}
