#include <iostream>

#include "mgfx/ShadowOwnershipPolicy.h"

namespace {

bool matches(const mgfx::RenderQuality& quality, bool cascadedShadows,
             bool shadowAtlas) {
    const mgfx::ShadowOwnershipPlan plan =
        mgfx::resolveShadowOwnershipPlan(quality);
    return plan.cascadedShadows == cascadedShadows &&
           plan.shadowAtlas == shadowAtlas;
}

}  // namespace

int main() {
    if (!matches(mgfx::RenderQuality::basic(), false, false) ||
        !matches(mgfx::RenderQuality::mobile(), true, false) ||
        !matches(mgfx::RenderQuality::standard(), true, true)) {
        std::cerr << "shadow ownership preset policy mismatch\n";
        return 1;
    }

    if (mgfx::resolveShadowOwnershipPlan(mgfx::RenderQuality::standard(), 0)
            .shadowAtlas) {
        std::cerr << "zero-sized atlas must not acquire atlas ownership\n";
        return 1;
    }

    mgfx::RenderQuality noCascades = mgfx::RenderQuality::standard();
    noCascades.shadowsEnabled = false;
    if (!matches(noCascades, false, false)) {
        std::cerr << "disabled cascades must also disable the atlas\n";
        return 1;
    }

    mgfx::RenderQuality noAtlas = mgfx::RenderQuality::standard();
    noAtlas.shadowAtlasEnabled = false;
    if (!matches(noAtlas, true, false)) {
        std::cerr << "atlas policy must remain independent of cascades\n";
        return 1;
    }
    return 0;
}
