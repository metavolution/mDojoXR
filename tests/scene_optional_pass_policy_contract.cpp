#include <iostream>

#include "mgfx/SceneOptionalPassPolicy.h"

namespace {

bool expects(const mgfx::RenderQuality& quality, bool vrs, bool contact, bool reflections,
             bool fog, uint32_t contactDivisor = 1u, uint32_t reflectionsDivisor = 1u) {
    const mgfx::SceneOptionalPassPlan plan = mgfx::resolveSceneOptionalPassPlan(quality);
    return plan.variableRateShading == vrs &&
           plan.contactShadows == contact &&
           plan.screenSpaceReflections == reflections &&
           plan.clusteredVolumetricFog == fog &&
           plan.contactShadowsResolutionDivisor == contactDivisor &&
           plan.screenSpaceReflectionsResolutionDivisor == reflectionsDivisor;
}

}  // namespace

int main() {
    if (!expects(mgfx::RenderQuality::basic(), false, false, false, false, 1u, 1u) ||
        !expects(mgfx::RenderQuality::mobile(), false, false, false, false, 1u, 1u) ||
        !expects(mgfx::RenderQuality::standard(), false, false, false, false, 1u, 1u) ||
        !expects(mgfx::RenderQuality::high(), false, false, false, false, 1u, 1u) ||
        !expects(mgfx::RenderQuality::ultra(), false, true, true, true, 1u, 1u)) {
        std::cerr << "scene optional-pass preset policy mismatch\n";
        return 1;
    }

    mgfx::RenderQuality custom = mgfx::RenderQuality::basic();
    custom.contactShadowsEnabled = true;
    if (!expects(custom, false, true, false, false, 2u, 1u)) {
        std::cerr << "contact-shadow ownership or half-res divisor did not remain independent\n";
        return 1;
    }
    custom.contactShadowsEnabled = false;
    custom.screenSpaceReflectionsEnabled = true;
    if (!expects(custom, false, false, true, false, 1u, 2u)) {
        std::cerr << "SSR ownership or half-res divisor did not remain independent\n";
        return 1;
    }
    custom.screenSpaceReflectionsEnabled = false;
    custom.variableRateShadingEnabled = true;
    if (!expects(custom, true, false, false, false, 1u, 1u)) {
        std::cerr << "VRS ownership did not remain independent\n";
        return 1;
    }
    return 0;
}
