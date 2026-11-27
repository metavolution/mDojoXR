// Actual shader helper vs independent double-precision position differences.
#include "shader_frame_fixture.hpp"
#include "../../3dEpiSculpTMorph/forest_opus/ForestOpusWind.h"
#include <iostream>
#include <limits>

namespace shader {
#include "wind_frame_glsl.inc"
} // namespace shader

namespace {
using namespace shader;
int failures = 0, samples = 0;
void expect(bool condition, const char* message) {
    if (!condition && ++failures <= 15) std::cerr << "FAIL: " << message << '\n';
}
vec3 unit(vec3 v) { return v/length(v); }
float component(vec3 v, int i) { return i==0 ? v.x : i==1 ? v.y : v.z; }
bool near(double a, double b, double tolerance = 1e-4) {
    return std::fabs(a-b) <= tolerance*(1+std::fabs(b));
}
bool sameMatrix(mat3 a, mat3 b) {
    for (int c=0; c<3; ++c)
        for (int r=0; r<3; ++r)
            if (component(a[c],r) != component(b[c],r)) return false;
    return true;
}
using D = std::array<double,3>;

// Displacement-only oracle: no analytic derivative is duplicated here.
D reference(D q, mat3 m, vec3 translation, vec3 wind, float time, bool gusts, float strength) {
    D p{translation.x,translation.y,translation.z};
    for (int r=0; r<3; ++r)
        for (int c=0; c<3; ++c) p[r] += component(m[c],r)*q[c];
    const double speed = std::sqrt(double(wind.x)*wind.x+double(wind.y)*wind.y+double(wind.z)*wind.z);
    if (speed <= double(.001f)) return p;
    const D dir{wind.x/speed,wind.y/speed,wind.z/speed};
    const double pivot = std::max(q[1],0.0);
    const double phase = .5*(p[0]+p[2])+time*speed;
    double amp=1, lean=0;
    if (gusts) {
        const double horizontal = std::hypot(dir[0],dir[2]);
        const double gx=horizontal>double(1e-4f) ? dir[0]/horizontal : 1;
        const double gz=horizontal>double(1e-4f) ? dir[2]/horizontal : 0;
        const double across=-p[0]*gz+p[2]*gx;
        const double theta=.16*(p[0]*gx+p[2]*gz)-.6*speed*time
                          +.9*std::sin(.045*across+.07*time);
        const double crest=.5+.5*std::sin(theta);
        const double g=crest*crest*crest*(.6+.4*std::sin(.031*across-.05*time));
        amp=1+strength*(.55+1.7*g-1);
        lean=strength*.09*g;
    }
    const double shift=pivot*speed*(.1*std::sin(phase)*amp+lean);
    for (int r=0; r<3; ++r) p[r] += dir[r]*shift;
    p[1] += std::cos(2.5*phase)*.02*pivot*speed;
    return p;
}

void testDifferentialAndPositions() {
    const std::array<mat3,3> models{
        mat3(1.f), mat3({.8f,.4f,0},{-.3f,1.4f,.2f},{.1f,0,.6f}),
        mat3({1,.2f,0},{.3f,1,.1f},{.2f,.3f,1.2f})};
    const std::array<vec3,7> winds{
        vec3(0),vec3(.0009f,0,0),vec3(.001f,0,0),vec3(1.3f,0,.4f),
        vec3(1e-5f,1,1e-5f),vec3(0,1,0),vec3(-1.2f,.5f,.7f)};
    const vec3 translation{2,-3,4}, normal=unit({1,2,3});
    const vec3 tangent=unit(cross(normal,{0,1,0}));
    const vec3 second=unit(cross(normal,tangent));
    bool rejectsOldFrame = false;
    for (mat3 model : models) for (vec3 wind : winds)
    for (float time : {0.f,1.7f,19.f}) for (float y : {-.4f,0.f,.8f,2.1f})
    for (bool gusts : {false,true}) for (float strength : {0.f,.25f,1.f}) {
        ++samples;
        const vec3 q{.7f,y,-.6f}, world=model*q+translation;
        const unsigned flags=256u|(gusts ? 8192u : 0u);
        const auto actual=evaluateWindFlags(flags,world,y,model,wind,time,strength);
        const auto direct=sampleWindFrame(world,y,model,wind,time,gusts,strength,true);
        expect(sameMatrix(actual.linearModel,direct.linearModel),"shader must consume the supported derivative");
        const auto cpu=epi_sculpt::forest_opus::windSwayOffset(
            {world.x,world.y,world.z},y,time,{wind.x,wind.y,wind.z},gusts);
        const vec3 legacy=world+vec3(cpu.x,cpu.y,cpu.z);
        if (!gusts || strength==1.f) for (int r=0; r<3; ++r)
            expect(near(component(actual.position,r),component(legacy,r),1e-5),
                   "default wind must preserve the existing Forest Opus equation");
        const auto repeated=evaluateWindFlags(flags,world,y,model,wind,time,strength);
        expect(sameMatrix(actual.linearModel,repeated.linearModel),"frozen phase must produce repeatable frames");
        if (y<=0 || length(wind)<=.001f)
            expect(sameMatrix(actual.linearModel,model),"inactive pivot/wind must preserve the model frame");
        if (y==0) continue; // The declared kink convention uses the inactive side.

        D local{q.x,q.y,q.z};
        mat3 finiteDifference(0.f);
        for (int c=0; c<3; ++c) {
            D plus=local, minus=local;
            const double step=1e-4;
            plus[c]+=step; minus[c]-=step;
            const auto hi=reference(plus,model,translation,wind,time,gusts,strength);
            const auto lo=reference(minus,model,translation,wind,time,gusts,strength);
            float column[3]{};
            for (int r=0; r<3; ++r) {
                const double derivative=(hi[r]-lo[r])/(2*step);
                expect(near(component(actual.linearModel[c],r),derivative),
                       "analytic wind Jacobian must match independent position differences");
                column[r]=float(derivative);
            }
            finiteDifference[c]=vec3(column[0],column[1],column[2]);
        }
        vec3 n{0,0,0}; vec4 t({0,0,0},0);
        transformMeshFrame(actual.linearModel,normal,tangent,1,n,t);
        expect(std::fabs(dot(unit(n),unit(finiteDifference*tangent)))<=1e-4f
            && std::fabs(dot(unit(n),unit(finiteDifference*second)))<=1e-4f,
               "transported normals must be orthogonal to both deformed surface tangents");
        vec3 oldN{0,0,0}; vec4 oldT({0,0,0},0);
        transformMeshFrame(model,normal,tangent,1,oldN,oldT);
        rejectsOldFrame |= std::fabs(dot(unit(oldN),unit(finiteDifference*tangent)))>1e-3f;
    }
    expect(rejectsOldFrame,"fixtures must expose the previous undeformed-frame error");
}

void testFlagsAndFallback() {
    const mat3 model({1,.2f,0},{.1f,1,.2f},{0,0,1});
    const vec3 world{2,3,4},wind{1.3f,0,.4f};
    for (unsigned flags : {0u,8192u,256u|512u,256u|1024u,256u|512u|1024u|8192u}) {
        const auto actual=evaluateWindFlags(flags,world,1.2f,model,wind,2.f);
        expect(sameMatrix(actual.linearModel,model),"disabled/skin/relief branches must preserve their frame");
        const auto cpu=epi_sculpt::forest_opus::windSwayOffset(
            {world.x,world.y,world.z},1.2f,2.f,{wind.x,wind.y,wind.z},(flags&8192u)!=0);
        const vec3 expected=world+((flags&256u) ? vec3(cpu.x,cpu.y,cpu.z) : vec3(0));
        for (int r=0; r<3; ++r)
            expect(near(component(actual.position,r),component(expected,r),1e-5),
                   "unsupported frames must retain wind displacement; disabled wind must not move");
    }
    const float nan=std::numeric_limits<float>::quiet_NaN();
    const auto rejected=evaluateWindFlags(256u,world,1.f,model,{nan,0,0},2.f);
    expect(rejected.position.x==world.x && rejected.position.y==world.y
        && rejected.position.z==world.z && sameMatrix(rejected.linearModel,model),
           "nonfinite speed must preserve the original skipped-wind behavior");
    const auto singular=sampleWindFrame(world,1.f,mat3(0.f),wind,2.f,true,1.f,true);
    vec3 normal{1,0,0}; vec4 tangent({0,0,1},1);
    transformMeshFrame(singular.linearModel,{1,0,0},{0,0,1},1,normal,tangent);
    expect(normal.x==1 && normal.y==0 && normal.z==0
        && tangent.x==0 && tangent.y==0 && tangent.z==1 && tangent.w==1,
           "singular wind maps must use the existing local-frame fallback");
    // Bank encoding limits horizontal sway using the full-gust upper bound.
    const float limit=.25f/(.315f*1.1f);
    for (float strength : {0.f,.25f,1.f}) for (float phase : {0.f,1.f,4.f,10.f,30.f}) {
        const auto bank=evaluateWindFlags(256u|8192u,world,1.1f,model,{30.f,0.f,20.f},phase,strength,-10000.f-limit);
        const float dx=bank.position.x-world.x,dz=bank.position.z-world.z;
        expect(std::hypot(dx,dz)<=.2501f,"bank gust displacement must remain within its footprint budget");
    }
}
} // namespace

int main() {
    testDifferentialAndPositions();
    testFlagsAndFallback();
    if (failures) { std::cerr << failures << " failures\n"; return 1; }
    std::cout << "wind frame: " << samples << " samples; finite differences, surface frames, positions, flags and fallback passed\n";
}
