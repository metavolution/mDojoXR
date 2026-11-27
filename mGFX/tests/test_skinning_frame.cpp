// Tiny host adapter for actual GLSL frame arithmetic. The Python runner extracts
// the production helper and skinning-frame branch; no renderer or GLM is linked.
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include "shader_frame_fixture.hpp"

namespace shader {
// Generated from mesh_frame.glsl and mesh.vert by test_skinning_frame.py.
#include "skinning_frame_glsl.inc"
} // namespace shader

namespace {
using namespace shader;
int failures = 0;
void expect(bool ok, const char* message) {
    if (!ok) { ++failures; std::cerr << "FAIL: " << message << '\n'; }
}
vec3 unit(vec3 v) { return v / std::sqrt(dot(v,v)); }
vec3 xyz(vec4 v) { return {v.x,v.y,v.z}; }
bool close(vec3 a, vec3 b, float tolerance = 1e-5f) {
    return std::fabs(a.x-b.x) <= tolerance && std::fabs(a.y-b.y) <= tolerance
        && std::fabs(a.z-b.z) <= tolerance;
}
mat3 diagonal(float x, float y, float z) { return {{x,0,0}, {0,y,0}, {0,0,z}}; }
mat3 rotation(float angle) {
    const float c = std::cos(angle), s = std::sin(angle);
    return {{c,s,0}, {-s,c,0}, {0,0,1}};
}

// Independent row-major double-precision Gauss-Jordan inverse, not cofactors.
struct Oracle { vec3 normal; float orientation; };
Oracle oracle(mat3 m, vec3 n) {
    const auto component = [](vec3 v, int i) { return i==0 ? v.x : i==1 ? v.y : v.z; };
    double a[3][6]{};
    for (int r=0; r<3; ++r) {
        for (int c=0; c<3; ++c) a[r][c] = component(m[c],r);
        a[r][r+3] = 1;
    }
    double determinant = 1;
    for (int c=0; c<3; ++c) {
        int pivot = c;
        for (int r=c+1; r<3; ++r)
            if (std::fabs(a[r][c]) > std::fabs(a[pivot][c])) pivot = r;
        if (a[pivot][c] == 0) throw std::runtime_error("singular oracle fixture");
        if (pivot != c) {
            for (int j=0; j<6; ++j) std::swap(a[c][j],a[pivot][j]);
            determinant = -determinant;
        }
        const double d = a[c][c];
        determinant *= d;
        for (double& v : a[c]) v /= d;
        for (int r=0; r<3; ++r) {
            if (r==c) continue;
            const double factor = a[r][c];
            for (int j=0; j<6; ++j) a[r][j] -= factor*a[c][j];
        }
    }
    double result[3]{};
    for (int r=0; r<3; ++r)
        for (int c=0; c<3; ++c) result[r] += a[c][r+3]*component(n,c);
    const double length = std::sqrt(result[0]*result[0]+result[1]*result[1]+result[2]*result[2]);
    return {{float(result[0]/length),float(result[1]/length),float(result[2]/length)},
            determinant < 0 ? -1.f : 1.f};
}

void testAffineFrames() {
    const mat3 identity(1.f);
    const mat3 shear({1,.3f,0}, {.4f,1,.2f}, {.1f,.1f,1});
    const mat3 r = rotation(.7f), s = diagonal(2,.5f,3);
    // A nonsingular weighted blend of two joint linear maps.
    const mat3 blend(.35f*r[0]+.65f*s[0], .35f*r[1]+.65f*s[1], .35f*r[2]+.65f*s[2]);
    const std::array<std::array<mat3,2>,8> fixtures{{
        {identity, identity}, {rotation(.4f), rotation(-.8f)},
        {identity,s}, {rotation(.3f)*s,shear}, {shear,blend},
        {diagonal(-2,3,1),diagonal(1,.5f,2)},
        {diagonal(-2,3,1),diagonal(-1,.5f,2)},
        {diagonal(1e-10f,2e-10f,3e-10f),diagonal(1e10f,5e9f,1e10f/3)}
    }};
    const vec3 n = unit({1,2,3}), t = unit(cross(n,{0,1,0}));
    for (const auto& pair : fixtures) {
        const mat3 model = pair[0], skin = pair[1], total = model*skin;
        const Oracle reference = oracle(total,n);
        for (float handedness : {-1.f,0.f,1.f}) {
            vec3 actualN{0,0,0}; vec4 actualT({0,0,0},0);
            evaluateFrame(512u,model,skin,n,t,handedness,actualN,actualT);
            expect(dot(unit(actualN),reference.normal) >= 1.f-1e-5f,
                   "skinned normal must match inverse-transpose(model * skin)");
            expect(std::fabs(dot(unit(actualN),unit(xyz(actualT)))) <= 1e-5f,
                   "normal must remain perpendicular to transformed tangent");
            expect(dot(unit(xyz(actualT)),unit(total*t)) >= 1.f-1e-5f,
                   "tangent must follow the total forward transform");
            expect(actualT.w == (handedness < 0 ? -1.f : 1.f)*reference.orientation,
                   "total orientation must affect tangent handedness exactly once");
        }
    }
    vec3 legacyN{0,0,0}; vec4 legacyT({0,0,0},0);
    transformMeshFrame(identity,s*n,s*t,1,legacyN,legacyT);
    expect(dot(unit(legacyN),oracle(s,n).normal) < .99f,
           "nonuniform fixture must reject the previous forward-normal rule");
}

void testIdentityAndExcludedCombinations() {
    const mat3 model = rotation(.3f)*diagonal(.01f,.02f,.03f);
    const mat3 skin({2,.1f,0}, {.4f,.5f,.2f}, {0,.2f,3});
    const vec3 n = unit({1,2,3}), t = unit(cross(n,{0,1,0}));
    vec3 rigidN{0,0,0}; vec4 rigidT({0,0,0},0);
    transformMeshFrame(model,n,t,-1,rigidN,rigidT);
    for (unsigned flags : {0u,512u}) {
        vec3 actualN{0,0,0}; vec4 actualT({0,0,0},0);
        evaluateFrame(flags,model,flags ? mat3(1.f) : skin,n,t,-1,actualN,actualT);
        expect(close(actualN,rigidN) && close(xyz(actualT),xyz(rigidT)) && actualT.w==rigidT.w,
               "identity skin / skinning disabled must preserve rigid frames");
    }
    vec3 legacyN{0,0,0}; vec4 legacyT({0,0,0},0);
    transformMeshFrame(model,skin*n,skin*t,-1,legacyN,legacyT);
    for (unsigned flags : {512u|256u,512u|1024u,512u|256u|1024u}) {
        vec3 actualN{0,0,0}; vec4 actualT({0,0,0},0);
        evaluateFrame(flags,model,skin,n,t,-1,actualN,actualT);
        expect(close(actualN,legacyN) && close(xyz(actualT),xyz(legacyT)) && actualT.w==legacyT.w,
               "wind/relief combinations must retain their existing frame convention");
    }
}

void testDegenerateFallback() {
    const vec3 n = unit({1,2,3}), t = unit(cross(n,{0,1,0}));
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (const mat3 skin : {mat3(0.f),diagonal(1,0,1),diagonal(nan,1,1)}) {
        vec3 actualN{0,0,0}; vec4 actualT({0,0,0},0);
        evaluateFrame(512u,mat3(1.f),skin,n,t,-1,actualN,actualT);
        expect(close(actualN,n) && close(xyz(actualT),t) && actualT.w==-1,
               "singular/nonfinite total map must retain the existing local-frame fallback");
    }
}
} // namespace

int main() {
    testAffineFrames();
    testIdentityAndExcludedCombinations();
    testDegenerateFallback();
    if (failures) return 1;
    std::cout << "skinning frame: affine oracle, orthogonality, orientation, identity, exclusions and fallback passed\n";
}
