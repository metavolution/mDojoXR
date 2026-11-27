#include <iostream>

#include "mgfx/RenderQuality.h"

namespace {

bool checkRequestedVrsNeedsAttachmentCapability() {
    return !mgfx::resolveVariableRateShadingEnabled(false, false)
        && !mgfx::resolveVariableRateShadingEnabled(false, true)
        && !mgfx::resolveVariableRateShadingEnabled(true, false)
        && mgfx::resolveVariableRateShadingEnabled(true, true);
}

} // namespace

int main() {
    if (!checkRequestedVrsNeedsAttachmentCapability()) {
        std::cerr << "VRS capability policy contract failed\n";
        return 1;
    }
    return 0;
}
