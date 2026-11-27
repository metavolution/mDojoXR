#include "mgfx/RenderOwnershipDrift.h"
#include <iostream>

int main() {
    mgfx::RenderQuality quality = mgfx::RenderQuality::high();
    quality.shadowsEnabled = true;
    quality.shadowAtlasEnabled = true;
    const auto none = mgfx::resolveShadowOwnershipPlan(quality, 0);
    const auto one = mgfx::resolveShadowOwnershipPlan(quality, 1);
    const auto two = mgfx::resolveShadowOwnershipPlan(quality, 2);
    const auto odd = mgfx::resolveShadowOwnershipPlan(quality, 3);
    if (none.shadowAtlas || none.shadowAtlasCapacity || one.shadowAtlas || one.shadowAtlasCapacity ||
        !two.shadowAtlas || !two.shadowAtlasCapacity || !odd.shadowAtlas || !odd.shadowAtlasCapacity)
        return 1;
    mgfx::RenderOwnershipSnapshot owned{};
    owned.shadows = two;
    if (mgfx::resolveRenderOwnershipDrift(quality, owned).shadowAtlas) return 2;
    owned.shadows = one;
    if (mgfx::resolveRenderOwnershipDrift(quality, owned).shadowAtlas) return 3;
    quality.shadowAtlasEnabled = false;
    owned.shadows = two;
    if (!mgfx::resolveRenderOwnershipDrift(quality, owned).shadowAtlas) return 4;
    std::cout << "shadow atlas capacity and drift passed\n";
}
