#include <cstdint>
#include <iostream>

#include "CullingPass.h"

namespace {

bool checkDescriptorSlotsTrackConfiguredFrames() {
    return mgfx::CullingPass::descriptorSetCountForFrames(0) == 0
        && mgfx::CullingPass::descriptorSetCountForFrames(1) == 6
        && mgfx::CullingPass::descriptorSetCountForFrames(2) == 12
        && mgfx::CullingPass::descriptorSetCountForFrames(3) == 18;
}

} // namespace

int main() {
    if (!checkDescriptorSlotsTrackConfiguredFrames()) {
        std::cerr << "culling descriptor frame-slot contract failed\n";
        return 1;
    }
    return 0;
}
