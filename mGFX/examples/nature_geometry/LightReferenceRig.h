#pragma once
#include "mgfx/pbr/Light.h"
#include <cmath>

namespace nature_example {
inline mgfx::pbr::LightSourceRegistry denseLightReferenceRig() {
    mgfx::pbr::LightSourceRegistry lights{};
    constexpr unsigned count=160;
    constexpr float tau=6.2831853071795864769f;
    for(unsigned i=0;i<count;++i) {
        const unsigned slot=i+i/4; // Real None holes at 4, 9, ...
        auto& light=lights.slots[slot];light.kind=mgfx::pbr::LightKind::Point;
        const float angle=tau*float(i)/float(count);
        light.positionOrDirection={2.4f*std::cos(angle),2.2f+0.3f*std::sin(3*angle),2.4f*std::sin(angle)};
        light.rangeMeters=0; // Culler and shader interpret zero range as unlimited.
        light.color=i<104?mgfx::math::vec3(.25f,.45f,1):mgfx::math::vec3(1,.3f,.1f);
        light.radiance=i<104?.05f:.15f;
    }
    return lights;
}
} // namespace nature_example
