#include "mgfx/ShadowCasterBounds.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void require(bool condition,const char* message) { if (!condition) throw std::runtime_error(message); }
}
int main() try {
    using namespace mgfx;
    const FrameShadowCasterBounds bounds{{-4,-2,-8},{90,12,15}};
    require(validShadowCasterBounds(bounds),"valid caster bounds refused");
    const glm::dvec3 lowSun=glm::normalize(glm::dvec3(1,.017,0));
    const double support=shadowCasterUpstreamMaximum(bounds,lowSun);
    for (int i=0;i<8;++i) {
        glm::dvec3 corner;
        for (int axis=0;axis<3;++axis) corner[axis]=(i&(1<<axis))?bounds.maximum[axis]:bounds.minimum[axis];
        require(glm::dot(corner,lowSun)<=support+1e-12,"AABB support omitted a caster corner");
    }
    const auto near=shadowCasterNearZ(bounds,lowSun,-5,10,5);
    require(near && *near>support && *near>15,"offscreen low-sun caster exceeds fitted upstream depth");
    auto invalid=bounds;invalid.maximum.x=invalid.minimum.x-1;
    require(!validShadowCasterBounds(invalid) && !shadowCasterNearZ(invalid,lowSun,-5,10,5),
            "inverted bounds must not claim complete coverage");
    invalid=bounds;invalid.maximum.y=std::numeric_limits<float>::quiet_NaN();
    require(!validShadowCasterBounds(invalid),"nonfinite bounds must not claim complete coverage");
    const glm::dvec3 world(3,7,-4);
    const auto mirrored=reflectShadowReceiver(world,2.5);
    require(mirrored==glm::dvec3(3,-2,-4),"horizontal receiver mirror is incorrect");
    const auto original=reflectShadowReceiver(mirrored,2.5);
    require(original==world,"receiver mirror is not involutive");
    FrameViews family;
    require(!family.directionalCasterBounds && !family.planarReflectionPlane &&
            !FrameShadowCascades{}.completeCasterCoverage,"default must not promise complete coverage");
    std::cout<<"shadow caster bounds passed\n"; return 0;
} catch (const std::exception& e) { std::cerr<<e.what()<<'\n';return 1; }
