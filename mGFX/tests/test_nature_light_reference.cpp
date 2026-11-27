#include "../examples/nature_geometry/LightReferenceRig.h"
#include <cmath>
#include <iostream>

int main() {
    const auto lights=nature_example::denseLightReferenceRig();
    const auto stats=lights.snapshot();
    if(stats.activeCount!=160 || stats.occupiedSlotSpan!=199 || stats.capacity!=4096) return 1;
    unsigned active=0,holes=0,late=0;
    for(unsigned slot=0;slot<stats.occupiedSlotSpan;++slot) {
        const auto& light=lights.slots[slot];
        if(light.kind==mgfx::pbr::LightKind::None) {++holes;continue;}
        if(light.kind!=mgfx::pbr::LightKind::Point || light.rangeMeters!=0 || light.radiance<=0 ||
           !std::isfinite(light.positionOrDirection.x) || !std::isfinite(light.positionOrDirection.y) ||
           !std::isfinite(light.positionOrDirection.z)) return 2;
        ++active;if(slot>=128)++late;
    }
    if(active!=160 || holes!=39 || late==0) return 3;
    std::cout<<"dense reference: 160 unlimited-range lights, 39 holes, "<<late<<" beyond slot 127\n";
}
