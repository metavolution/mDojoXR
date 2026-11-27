#include <iostream>

#include "mgfx/PresentationAttachmentPolicy.h"

namespace {

bool matches(const mgfx::RenderQuality& quality, bool opaqueSceneCapture,
             bool normalGBuffer) {
    const mgfx::PresentationAttachmentPlan plan =
        mgfx::resolvePresentationAttachmentPlan(quality);
    return plan.opaqueSceneCapture == opaqueSceneCapture &&
           plan.normalGBuffer == normalGBuffer;
}

}  // namespace

int main() {
    if (!matches(mgfx::RenderQuality::basic(), false, false) ||
        !matches(mgfx::RenderQuality::standard(), false, false) ||
        !matches(mgfx::RenderQuality::ultra(), true, true)) {
        std::cerr << "presentation attachment preset policy mismatch\n";
        return 1;
    }

    mgfx::RenderQuality gtao = mgfx::RenderQuality::basic();
    gtao.ambientOcclusionEnabled = true;
    gtao.ambientOcclusionMode = mgfx::AmbientOcclusionMode::GTAO;
    if (!matches(gtao, false, true)) {
        std::cerr << "GTAO must own the normal G-buffer attachment\n";
        return 1;
    }

    mgfx::RenderQuality ssgi = mgfx::RenderQuality::basic();
    ssgi.screenSpaceGlobalIlluminationEnabled = true;
    if (!matches(ssgi, false, true)) {
        std::cerr << "SSGI must own the normal G-buffer attachment\n";
        return 1;
    }

    mgfx::RenderQuality taa = mgfx::RenderQuality::basic();
    taa.antialiasingTAA = true;
    if (!matches(taa, false, true)) {
        std::cerr << "TAA must own the normal/velocity G-buffer attachment plan\n";
        return 1;
    }

    mgfx::RenderQuality vrs = mgfx::RenderQuality::basic();
    vrs.variableRateShadingEnabled = true;
    if (!matches(vrs, false, true)) {
        std::cerr << "VRS must own the normal/velocity G-buffer attachment plan\n";
        return 1;
    }
    return 0;
}
