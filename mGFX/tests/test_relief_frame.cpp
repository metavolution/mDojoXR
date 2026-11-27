// Actual relief GLSL versus independent surface-position differences.
#include "shader_frame_fixture.hpp"
#include <iostream>

namespace shader {
#include "relief_frame_glsl.inc"
} // namespace shader

namespace {
using namespace shader;
int failures=0, samples=0;
void expect(bool condition, const char* message) {
    if (!condition && ++failures<=15) std::cerr << "FAIL: " << message << '\n';
}
struct Surface {
    double a,b,quadU,quadV,mixed;
    double field(double u,double v) const {
        return .1+a*u+b*v+quadU*u*u+quadV*v*v+mixed*u*v;
    }
    double height(double x,double y,double scale,double cap) const {
        if (cap!=0 && x*x+y*y>=1) return 0;
        return scale*field((x+1)/2,(y+1)/2)
             + (cap==0 ? 0 : cap*std::sqrt(1-x*x-y*y));
    }
};

void testSurfaceFrames() {
    const std::array<Surface,3> fields{{{0,0,0,0,0},{.2,-.15,0,0,0},{.1,.12,.08,-.03,.06}}};
    const std::array<vec2,3> steps{{{1.f/64,1.f/64},{1.f/1024,1.f/127},{1.f/4096,1.f/512}}};
    const std::array<vec2,4> points{{{.2f,.1f},{-.45f,.3f},{.96f,.05f},{.85f,.7f}}};
    const mat3 model({.8f,.3f,0},{-.2f,1.4f,.1f},{.1f,0,.6f});
    bool rejectsOldSlope=false, rejectsOldTangent=false;
    for (const auto& field : fields) for (vec2 step : steps) for (vec2 point : points)
    for (float scale : {0.f,.35f,-.5f}) for (float cap : {0.f,1.2f}) {
        ++samples;
        const float u=(point.x+1)*.5f,v=(point.y+1)*.5f;
        const float hl=float(field.field(u-step.x,v)),hr=float(field.field(u+step.x,v));
        const float hd=float(field.field(u,v-step.y)),hu=float(field.field(u,v+step.y));
        const bool outside=cap!=0 && point.x*point.x+point.y*point.y>=1;
        vec2 gradient{0,0};
        if (cap!=0 && !outside) {
            const float z=std::sqrt(1-point.x*point.x-point.y*point.y);
            gradient={-cap*point.x/z,-cap*point.y/z};
        }
        vec3 normal{0,0,1},tangent{1,0,0};
        evaluateReliefFrame(step,scale,hl,hr,hd,hu,gradient,outside,normal,tangent);
        const double delta=1e-5;
        const double sx=(field.height(point.x+delta,point.y,scale,cap)
                        -field.height(point.x-delta,point.y,scale,cap))/(2*delta);
        const double sy=(field.height(point.x,point.y+delta,scale,cap)
                        -field.height(point.x,point.y-delta,scale,cap))/(2*delta);
        const vec3 du{1,0,float(sx)},dv{0,1,float(sy)};
        const vec3 expectedNormal=normalize(cross(du,dv));
        expect(dot(normal,expectedNormal)>=1.f-1e-5f,"relief normal must match independently differentiated positions");
        expect(dot(tangent,normalize(du))>=1.f-1e-5f,"relief tangent must follow the displaced +U direction");
        expect(std::fabs(dot(normal,normalize(du)))<=1e-4f
            && std::fabs(dot(normal,normalize(dv)))<=1e-4f,
               "relief normal must be perpendicular to both surface derivatives");
        expect(std::fabs(dot(normal,tangent))<=1e-5f,"local relief TBN must be orthogonal");
        vec3 worldNormal{0,0,0}; vec4 worldTangent({0,0,0},0);
        transformMeshFrame(model,normal,tangent,1,worldNormal,worldTangent);
        expect(std::fabs(dot(normalize(worldNormal),normalize(model*du)))<=1e-4f
            && std::fabs(dot(normalize(worldNormal),normalize(model*dv)))<=1e-4f,
               "nonuniform model transport must preserve relief orthogonality");
        if (outside || (scale==0 && cap==0))
            expect(normal.x==0 && normal.y==0 && normal.z==1
                && tangent.x==1 && tangent.y==0 && tangent.z==0,
                   "flat relief must retain the dense-grid +Z/+X frame");
        const vec3 oldDx{2*step.x,0,(hr-hl)*scale+2*step.x*gradient.x};
        const vec3 oldDy{0,2*step.y,(hu-hd)*scale+2*step.y*gradient.y};
        rejectsOldSlope |= dot(normalize(cross(oldDx,oldDy)),expectedNormal)<.9999f;
        rejectsOldTangent |= dot(vec3(1,0,0),normalize(du))<.9999f;
    }
    expect(rejectsOldSlope,"fixtures must reject the old doubled field slope");
    expect(rejectsOldTangent,"fixtures must reject the old flat tangent");
}
} // namespace

int main() {
    testSurfaceFrames();
    if (failures) { std::cerr << failures << " failures\n"; return 1; }
    std::cout << "relief frame: " << samples << " surface cases; metric, tangent, cap, flat frame and model transport passed\n";
}
