#include <iostream>

#include "mgfx/EnvironmentIblPolicy.h"

namespace {

bool expect(const mgfx::RenderQuality& quality, bool consumer, bool requested,
            bool ambientEnabled, bool iblEnabled) {
    const mgfx::EnvironmentIblPlan plan =
        mgfx::resolveEnvironmentIblPlan(quality, consumer);
    return mgfx::environmentIblRequested(quality) == requested &&
           mgfx::atmosphereIblEnabled(quality) == ambientEnabled &&
           plan.keepDescriptorStub &&
           plan.allocateRealCubes == iblEnabled &&
           plan.bootBake == iblEnabled &&
           plan.tickBake == iblEnabled &&
           plan.useBakedAmbient == iblEnabled;
}

}  // namespace

int main() {
    if (!expect(mgfx::RenderQuality::basic(), true, false, false, false) ||
        !expect(mgfx::RenderQuality::mobile(), true, false, false, false) ||
        !expect(mgfx::RenderQuality::standard(), true, false, false, false) ||
        !expect(mgfx::RenderQuality::high(), true, true, true, true) ||
        !expect(mgfx::RenderQuality::high(), false, true, true, false)) {
        std::cerr << "desktop IBL tier policy mismatch\n";
        return 1;
    }

    mgfx::RenderQuality custom = mgfx::RenderQuality::high();
    custom.envIBLEnabled = true;
    if (!expect(custom, true, true, true, true)) {
        std::cerr << "custom enabled IBL did not own its bake path\n";
        return 1;
    }
    custom.atmosphereIBLEnabled = false;
    if (!expect(custom, true, true, false, false)) {
        std::cerr << "disabled atmosphere still owned an unused IBL bake path\n";
        return 1;
    }

    mgfx::RenderQuality analyticalHigh = mgfx::RenderQuality::high();
    analyticalHigh.envIBLEnabled = false;
    if (!expect(analyticalHigh, true, true, true, false)) {
        std::cerr << "High analytical ambient did not retain zero/stub cube ownership\n";
        return 1;
    }

    mgfx::RenderQuality unsafeStandard = mgfx::RenderQuality::standard();
    unsafeStandard.atmosphereIBLEnabled = true;
    unsafeStandard.envIBLEnabled = true;
    if (!expect(unsafeStandard, true, true, false, false)) {
        std::cerr << "hand-enabled Standard environment path did not fail closed\n";
        return 1;
    }
    if (!mgfx::normalizeEnvironmentIblRequest(unsafeStandard) ||
        !expect(unsafeStandard, true, false, false, false)) {
        std::cerr << "lower-tier request was not normalized to the zero/stub path\n";
        return 1;
    }

    mgfx::RenderQuality high = mgfx::RenderQuality::high();
    if (mgfx::normalizeEnvironmentIblRequest(high) ||
        !expect(high, true, true, true, true)) {
        std::cerr << "High environment path was unexpectedly normalized\n";
        return 1;
    }
    return 0;
}
