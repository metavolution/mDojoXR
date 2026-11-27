// Device-free exercise of the production frame classifier and demand predicates.
#include "mgfx/FrameDrawIndex.h"
#include <cassert>
#include <vector>

int main() {
    using namespace mgfx;
    constexpr auto surface = pbr::kFeatureFlagWaterSurfaceOnly;
    constexpr auto planar = pbr::kFeatureFlagPlanarReflection;
    std::vector<Drawable::Item> items(1);
    auto& water = items[0];
    water.translucent = true;
    water.viewMask = kDrawViewMain;
    water.usesSceneDepthWater = true;
    water.usesRefraction = true;
    water.featureFlags = surface | planar;
    FrameDrawIndex index(4, 4);
    auto check = [&](bool capture, bool reflection, bool surfaceReflection) {
        index.rebuild(items);
        assert(index.hasRefractionConsumers() == capture);
        assert(index.hasPlanarReflectionConsumers() == reflection);
        assert(index.hasSurfaceOnlyPlanarConsumers() == surfaceReflection);
    };
    check(false, true, true);
    water.featureFlags = surface;
    check(false, false, false);
    water.featureFlags = planar;
    check(true, true, false);
    water.usesSceneDepthWater = false;
    check(true, false, false);
    water.usesSceneDepthWater = true;
    water.featureFlags = surface | planar;
    water.usesRefraction = false;
    check(false, false, false);
    water.usesRefraction = true;
    water.renderMode = pbr::RenderMode::DiffuseOnly;
    check(false, false, false);
    water.renderMode = pbr::RenderMode::Unlit;
    check(false, false, false);
    water.renderMode = pbr::RenderMode::Full;
    water.viewMask = kDrawViewShadow;
    check(false, false, false);
    water.viewMask = kDrawViewMain;
    water.translucent = false;
    check(false, false, false);
    water.translucent = true;
    check(false, true, true);
    water.viewMask = 0;
    check(false, false, false); // state resets between frames
}
