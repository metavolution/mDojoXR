// Bounds checked against the production GLSL wind displacement, adapted by the
// existing shader test harness. This fixture builds without configuring mGFX.
#include "mgfx/math/Bounds.h"
#include "shader_frame_fixture.hpp"
#include <array>
#include <cmath>
#include <iostream>
#include <limits>

namespace shader {
#include "wind_frame_glsl.inc"
}

namespace {
using namespace mgfx::math;
int failures = 0;
int samples = 0;
void expect(bool ok, const char* what) {
    if (!ok && ++failures <= 20) std::cerr << "FAIL: " << what << '\n';
}
shader::vec3 shaderVec(vec3 v) { return {v.x, v.y, v.z}; }
vec3 moved(vec3 world, float localY, vec3 wind, float time, bool gusts, float strength) {
    const auto v = shader::evaluateWindFlags(256u | (gusts ? 8192u : 0u),
        shaderVec(world), localY, shader::mat3(1.f), shaderVec(wind), time, strength).position;
    return {v.x, v.y, v.z};
}
bool contains(const BoundingSphere& sphere, vec3 point) {
    const double x = double(point.x) - sphere.center.x;
    const double y = double(point.y) - sphere.center.y;
    const double z = double(point.z) - sphere.center.z;
    return std::sqrt(x*x+y*y+z*z) <= double(sphere.radius) + 2e-5;
}
mat4 uniform(vec3 translation, float scale) {
    mat4 m(1.f);
    m[0][0] = m[1][1] = m[2][2] = scale;
    m[3] = vec4(translation, 1.f);
    return m;
}

void sampledShaderContainment() {
    const BoundingSphere sphere{vec3(.2f,.5f,-.3f), .8f};
    mat4 shear(1.f);
    shear[0] = vec4(.15f,.03f,0.f,0.f);
    shear[1] = vec4(.11f,.2f,.04f,0.f);
    shear[2] = vec4(.02f,.09f,.13f,0.f);
    shear[3] = vec4(2.f,-1.f,3.f,1.f);
    const std::array<mat4,4> matrices{mat4(1.f), uniform({2.f,-1.f,3.f}, .02f),
        uniform({2.f,-1.f,3.f}, -1.7f), shear};
    const std::array<vec3,8> points{sphere.center, sphere.center+vec3(.8f,0,0),
        sphere.center+vec3(-.8f,0,0), sphere.center+vec3(0,.8f,0),
        sphere.center+vec3(0,-.8f,0), sphere.center+vec3(0,0,.8f),
        sphere.center+vec3(0,0,-.8f), sphere.center+vec3(.48f,.64f,0)};
    const std::array<vec3,4> winds{vec3(6,0,0), vec3(0,6,0), vec3(0,0,-6),
                                   vec3(2,4,4)};
    for (const mat4& m : matrices) for (bool gust : {false,true}) {
        const auto mode = gust ? FoliageWindMode::Gusts : FoliageWindMode::SwayOnly;
        const auto direct = transformBoundingSphereWithWindSway(sphere,m,true,6.f,mode);
        const auto local = expandBoundingSphereForWorldSpaceWindSway(sphere,m,6.f,mode);
        const auto group = transformBoundingSphere(local,m);
        expect(std::isfinite(direct.radius) && std::isfinite(group.radius), "finite affine bounds");
        for (vec3 point : points) for (vec3 wind : winds)
        for (float t : {0.f, .7f, 3.f, 11.f, 39.f})
        for (float strength : {0.f,.5f,1.f}) {
            const vec3 world = vec3(m * vec4(point,1.f));
            const vec3 p = moved(world,point.y,wind,t,gust,strength);
            ++samples;
            expect(contains(direct,p), "direct transformed bound contains production wind");
            expect(contains(group,p), "locally inflated group bound contains production wind");
        }
    }
    // Compact transforms have a separate path and even a zero scale retains
    // world-space wind, which depends on the unscaled rest-local height.
    const vec3 translation(2.f,-1.f,3.f);
    for (float scale : {0.f, 1e-5f, -.02f, 1.f, -2.f}) for (bool gust : {false,true}) {
        const auto mode = gust ? FoliageWindMode::Gusts : FoliageWindMode::SwayOnly;
        const auto bound = transformBoundingSphereUniformWithWindSway(sphere,translation,scale,true,6.f,mode);
        for (vec3 point : points) for (vec3 wind : winds)
        for (float t : {0.f,3.f,11.f,39.f}) for (float strength : {0.f,.5f,1.f}) {
            const vec3 world = translation + scale*point;
            ++samples;
            expect(contains(bound,moved(world,point.y,wind,t,gust,strength)),
                   "compact bound contains production wind");
        }
    }
}

void oldMarginCounterexample() {
    // Search phase and position through the actual production function. The
    // point sphere makes displacement itself the required radius.
    const BoundingSphere point{vec3(0,1,0),0};
    const float oldMargin = .12f*6.f;
    bool rejectedOld = false;
    float largest = 0.f;
    for (int x=-20; x<=20; ++x) for (int z=-20; z<=20; ++z)
    for (int ti=0; ti<100; ++ti) {
        const vec3 translation(float(x)*2.f,0,float(z)*2.f);
        const vec3 world = translation + point.center;
        const vec3 p = moved(world,point.center.y,{6,0,0},float(ti)*.17f,true,1.f);
        const float displacement = glm::length(p-world);
        largest = std::max(largest,displacement);
        if (displacement > oldMargin + .01f) {
            rejectedOld = true;
            const auto bound = transformBoundingSphereWithWindSway(point,uniform(translation,1),true,6.f,FoliageWindMode::Gusts);
            expect(contains(bound,p), "gust counterexample is contained by new bound");
        }
    }
    expect(rejectedOld, "production gust displacement exceeds the old 0.12 bound");
    std::cout << "largest sampled point displacement: " << largest << " (old margin " << oldMargin << ")\n";
}

void admissionAndRegression() {
    const float inf=std::numeric_limits<float>::infinity();
    const float nan=std::numeric_limits<float>::quiet_NaN();
    const float tiny=std::numeric_limits<float>::denorm_min();
    const float max=std::numeric_limits<float>::max();
    const BoundingSphere s{vec3(0,1,0),1};
    expect(computeFoliageWindRadiusMargin(s) == computeFoliageWindRadiusMargin(s,6.f,FoliageWindMode::Gusts),
           "default mode provides gust coverage");
    expect(computeFoliageWindRadiusMargin(2.f,6.f,FoliageWindMode::SwayOnly) >= .12f*2.f*6.f,
           "plain sway margin remains conservative");
    expect(computeFoliageWindRadiusMargin(2.f,6.f,FoliageWindMode::Gusts) >= .335f*2.f*6.f,
           "gust margin covers independent component envelope");
    expect(computeFoliageWindRadiusMargin(-1.f,6.f,FoliageWindMode::Gusts)==0.f &&
           computeFoliageWindRadiusMargin(1.f,0.f,FoliageWindMode::Gusts)==0.f,
           "inactive height and speed have no margin");
    expect(computeFoliageWindRadiusMargin(tiny,tiny,FoliageWindMode::Gusts)>0.f,
           "positive subnormal margin rounds outward");
    for (float invalid : {nan,inf,-1.f})
        expect(std::isinf(computeFoliageWindRadiusMargin(1.f,invalid,FoliageWindMode::Gusts)),
               "invalid speed returns unavailable sentinel");
    expect(std::isinf(computeFoliageWindRadiusMargin(nan,6.f,FoliageWindMode::Gusts)), "invalid height sentinel");
    expect(std::isinf(computeFoliageWindRadiusMargin(max,max,FoliageWindMode::Gusts)), "overflow sentinel");
    expect(std::isinf(computeFoliageWindRadiusMargin(1.f,6.f,static_cast<FoliageWindMode>(255))),
           "unknown mode sentinel");
    for (const BoundingSphere bad : {BoundingSphere{vec3(nan,0,0),1}, BoundingSphere{vec3(0),-1},
                                      BoundingSphere{vec3(0),inf}}) {
        expect(std::isinf(computeFoliageWindRadiusMargin(bad,6.f,FoliageWindMode::Gusts)), "invalid sphere sentinel");
        expect(std::isinf(transformBoundingSphereWithWindSway(bad,mat4(1),true,6.f,FoliageWindMode::Gusts).radius),
               "invalid transformed sphere sentinel");
    }
    mat4 zero(1.f); zero[0][0]=zero[1][1]=zero[2][2]=0.f;
    expect(std::isinf(expandBoundingSphereForWorldSpaceWindSway(s,zero,6.f,FoliageWindMode::Gusts).radius),
           "zero group map cannot represent local wind margin");
    mat4 bad(1.f); bad[1][0]=inf;
    expect(std::isinf(expandBoundingSphereForWorldSpaceWindSway(s,bad,6.f,FoliageWindMode::Gusts).radius),
           "nonfinite group map sentinel");
    expect(std::isinf(transformBoundingSphereWithWindSway(s,bad,true,6.f,FoliageWindMode::Gusts).radius),
           "nonfinite full transform sentinel");
    expect(std::isinf(transformBoundingSphereUniformWithWindSway(s,{0,0,0},inf,true,6.f,FoliageWindMode::Gusts).radius),
           "nonfinite compact scale sentinel");
    const BoundingSphere huge{vec3(0,max,0),max};
    expect(std::isinf(transformBoundingSphereWithWindSway(huge,mat4(1),true,6.f,FoliageWindMode::Gusts).radius),
           "wind radius overflow sentinel");
    const auto base=transformBoundingSphere(s,uniform({2,3,4},-.5f));
    const auto noWind=transformBoundingSphereWithWindSway(s,uniform({2,3,4},-.5f),false,6.f,FoliageWindMode::Gusts);
    expect(base.center==noWind.center && base.radius==noWind.radius, "disabled wind preserves transformed sphere");
    const auto baseCompact=transformBoundingSphereUniform(s,{2,3,4},0.f);
    const auto noWindCompact=transformBoundingSphereUniformWithWindSway(s,{2,3,4},0.f,false,6.f,FoliageWindMode::Gusts);
    expect(baseCompact.center==noWindCompact.center && baseCompact.radius==noWindCompact.radius,
           "disabled compact wind preserves zero-scale sphere");
}
}
int main() {
    sampledShaderContainment(); oldMarginCounterexample(); admissionAndRegression();
    if (failures) { std::cerr << failures << " failures\n"; return 1; }
    std::cout << samples << " production shader containment samples passed\n";
}
