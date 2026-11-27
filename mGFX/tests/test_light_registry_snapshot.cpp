#include "mgfx/pbr/Light.h"
#include <iostream>

int main() {
    using namespace mgfx::pbr;
    LightSourceRegistry lights;
    lights.activeCount = 3000; // This public legacy field may be stale.
    auto s = lights.snapshot();
    if (s.activeCount != 0 || s.occupiedSlotSpan != 0 || s.capacity != 4096) return 1;
    lights.slots[2].kind = LightKind::Directional;
    lights.slots[4095].kind = LightKind::Point;
    s = lights.snapshot();
    if (s.activeCount != 2 || s.occupiedSlotSpan != 4096 || s.capacity != 4096) return 2;
    lights.slots[4095].kind = LightKind::None;
    s = lights.snapshot();
    if (s.activeCount != 1 || s.occupiedSlotSpan != 3 || s.capacity != 4096) return 3;
    for (auto& slot : lights.slots) slot.kind = LightKind::Point;
    s = lights.snapshot();
    if (s.activeCount != 4096 || s.occupiedSlotSpan != 4096 || s.capacity != 4096) return 4;
    std::cout << "light registry snapshot passed\n";
}
