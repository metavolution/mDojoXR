#include "mgfx/ShadowAtlasAdmission.h"

#include <cassert>
#include <limits>

int main() {
    mgfx::pbr::LightSourceRegistry registry{};
    mgfx::ShadowPassConfig config{};
    auto& invalidDirection = registry.slots[0];
    invalidDirection.kind = mgfx::pbr::LightKind::Directional;
    invalidDirection.castsShadow = true;
    invalidDirection.positionOrDirection = mgfx::math::vec3(0.0f);
    registry.slots[3].kind = mgfx::pbr::LightKind::Point;
    registry.slots[3].castsShadow = true;
    for (const auto slot : {4, 8, 9, 10, 11}) {
        registry.slots[slot].kind = mgfx::pbr::LightKind::Spot;
        registry.slots[slot].castsShadow = true;
    }
    registry.slots[12] = registry.slots[4];
    registry.slots[12].rangeMeters = config.shadowZNear;

    auto report = mgfx::admitShadowAtlasLights(registry, config, true);
    assert(report.requestedCount == 8 && report.unsupportedCount == 1);
    assert(report.invalidCount == 1 && report.unavailableCount == 0);
    assert(report.selectedCount == 4 && report.capacityRefusedCount == 2);
    assert((report.selectedSourceSlots == std::array<std::uint32_t, 4>{4, 8, 9, 10}));

    report = mgfx::admitShadowAtlasLights(registry, config, false);
    assert(report.selectedCount == 0 && report.unavailableCount == 7);
    assert(report.invalidCount == 0 && report.unsupportedCount == 1);
    for (auto slot : report.selectedSourceSlots)
        assert(slot == std::numeric_limits<std::uint32_t>::max());

    registry.slots[8].spotDirection.x = std::numeric_limits<float>::infinity();
    registry.slots[9].positionOrDirection = mgfx::math::vec3(1.0e30f);
    config.shadowAtlasSize = 0;
    report = mgfx::admitShadowAtlasLights(registry, config, true);
    assert(report.selectedCount == 0 && report.unavailableCount == 7);
    assert(report.invalidCount == 0 && report.unsupportedCount == 1);

    config.shadowAtlasSize = 2048;
    report = mgfx::admitShadowAtlasLights(registry, config, true);
    assert(report.invalidCount == 4 && report.selectedCount == 3);
    assert(report.capacityRefusedCount == 0 && report.unsupportedCount == 1);

    // Finite inputs can still collapse a projection through float overflow.
    mgfx::pbr::LightSourceRegistry directional{};
    directional.slots[0].kind = mgfx::pbr::LightKind::Directional;
    directional.slots[0].castsShadow = true;
    config.shadowAtlasSize = 2048;
    config.shadowOrthoHalfExtent = std::numeric_limits<float>::max();
    report = mgfx::admitShadowAtlasLights(directional, config, true);
    assert(report.invalidCount == 1 && report.selectedCount == 0);
}
