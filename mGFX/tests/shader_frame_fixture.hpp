// Minimal test-only GLSL arithmetic adapter. Production helpers are extracted
// verbatim; independent numerical oracles live in their respective fixtures.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace shader {
struct vec2 {
    float x, y;
    vec2(float a, float b) : x(a), y(b) {}
};
struct vec3 {
    float x, y, z;
    explicit vec3(float d = 0) : x(d), y(d), z(d) {}
    vec3(float a, float b, float c) : x(a), y(b), z(c) {}
};
struct vec4 {
    float x, y, z, w;
    vec4(vec3 v, float h) : x(v.x), y(v.y), z(v.z), w(h) {}
};
struct mat3 {
    std::array<vec3, 3> columns;
    mat3(vec3 a, vec3 b, vec3 c) : columns{a, b, c} {}
    explicit mat3(float d = 1) : mat3({d, 0, 0}, {0, d, 0}, {0, 0, d}) {}
    const vec3& operator[](int i) const { return columns[i]; }
    vec3& operator[](int i) { return columns[i]; }
};
inline vec3 operator+(vec3 a, vec3 b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
inline vec2 operator*(float s, vec2 v) { return {s*v.x,s*v.y}; }
inline vec3 operator*(float s, vec3 v) { return {s*v.x, s*v.y, s*v.z}; }
inline vec3 operator*(vec3 v, float s) { return s*v; }
inline vec3 operator/(vec3 v, float s) { return {v.x/s, v.y/s, v.z/s}; }
inline vec3& operator+=(vec3& a, vec3 b) { a = a+b; return a; }
inline vec3& operator*=(vec3& a, float s) { a = a*s; return a; }
inline vec3 operator*(mat3 m, vec3 v) { return v.x*m[0]+v.y*m[1]+v.z*m[2]; }
inline mat3 operator*(mat3 a, mat3 b) { return {a*b[0], a*b[1], a*b[2]}; }
inline vec3 abs(vec3 v) { return {std::fabs(v.x),std::fabs(v.y),std::fabs(v.z)}; }
using std::max;
using std::min;
using std::sin;
using std::cos;
using std::sqrt;
inline float mix(float a, float b, float t) { return a*(1.0f-t)+b*t; }
inline vec3 max(vec3 a, vec3 b) { return {max(a.x,b.x),max(a.y,b.y),max(a.z,b.z)}; }
inline std::array<bool,3> isnan(vec3 v) {
    return {std::isnan(v.x),std::isnan(v.y),std::isnan(v.z)};
}
inline std::array<bool,3> isinf(vec3 v) {
    return {std::isinf(v.x),std::isinf(v.y),std::isinf(v.z)};
}
inline bool any(std::array<bool,3> v) { return v[0] || v[1] || v[2]; }
inline float dot(vec3 a, vec3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
inline float length(vec3 v) { return std::sqrt(dot(v,v)); }
inline vec3 normalize(vec3 v) { return v/length(v); }
inline vec3 cross(vec3 a, vec3 b) {
    return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
}
} // namespace shader
