// lighting.inc is the current Island host function, extracted by the driver.
#include "mgfx/pbr/Atmosphere.h"
#include "mgfx/pbr/Light.h"
#include <glm/geometric.hpp>
#include <charconv>
#include <cmath>
#include <iostream>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string_view>

using namespace mgfx;
struct Engine {
    pbr::LightSourceRegistry lights;
    void setAtmosphere(const pbr::Atmosphere&) {}
    void setLights(const pbr::LightSourceRegistry& value) { lights=value; }
};
#include "lighting.inc"

int main() {
    if(parseIslandSunElevation("1")!=1.0 || parseIslandSunElevation("10")!=10.0 || parseIslandSunElevation("89")!=89.0)
        return 1;
    for(const char* input : {"0", "90", "nan", "inf", "10x", "", "-5"}) {
        bool rejected=false;
        try { (void)parseIslandSunElevation(input); } catch(const std::invalid_argument&) { rejected=true; }
        if(!rejected) { std::cerr<<"invalid island sun elevation accepted\n";return 1; }
    }
    Engine engine;
    const auto recorded=lighting(engine,islandSunDirection(std::nullopt));
    const auto packed=engine.lights.pack();
    const auto sun=packed[0];
    const math::vec3 expected=glm::normalize(math::vec3(.4f,.8f,-.3f));
    const math::vec3 actual(sun.positionKind);
    if (engine.lights.slots[0].kind!=pbr::LightKind::Directional ||
        sun.positionKind.w!=static_cast<float>(pbr::LightKind::Directional) ||
        !std::isfinite(actual.y) || actual.y<=0.0f || glm::length(actual-expected)>1e-6f ||
        glm::length(recorded-actual)>1e-6f ||
        sun.colorRadiance.x<=0.0f) {
        std::cerr << "island packed sunlight does not point above the surface\n";
        return 1;
    }
    for (double elevation : {1.0,10.0,45.0,89.0}) {
        const auto chosen=lighting(engine,islandSunDirection(elevation));
        const math::vec3 delivered(engine.lights.pack()[0].positionKind);
        const double actualDegrees=std::atan2(double(delivered.y),std::hypot(double(delivered.x),double(delivered.z))) * 180.0 / std::numbers::pi;
        const double horizontal=std::hypot(double(delivered.x),double(delivered.z));
        if (std::abs(actualDegrees-elevation)>1e-4 || horizontal<=0 ||
            std::abs(double(delivered.x)/horizontal-.8)>1e-6 ||
            std::abs(double(delivered.z)/horizontal+.6)>1e-6 || glm::length(chosen-delivered)>1e-6f) {
            std::cerr << "island packed sunlight elevation or azimuth mismatch\n";
            return 1;
        }
    }
}
