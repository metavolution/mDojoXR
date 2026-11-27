// Exercise the actual GLSL broad phase with the original per-sample test as oracle.
// This is a host floating-point check; it does not establish GPU driver behavior.
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <random>
#include <string_view>

using namespace glm;
#include "mist_ray_support_fixture.inc"

struct Ray {
    vec3 ro, rd, lo, hi;
    float start, step;
    int count;
    float jitter;
    vec3 supportLo, supportHi;
};

static bool rejected(const Ray& r) {
    return mistRayMissesSamplingSupport(r.ro, r.rd, r.lo, r.hi, r.start,
                                        r.step, r.count, r.jitter,
                                        r.supportLo, r.supportHi);
}

// This is the exact original fragment-loop expression and support predicate,
// independently evaluated for *every* lattice sample, not an endpoint test.
static bool admitted(const Ray& r, int index) {
    const vec3 position = r.ro + r.rd * (r.start + (float(index) + r.jitter) * r.step);
    const vec3 uvw = (position - r.lo) / (r.hi - r.lo);
    return !any(lessThan(uvw, r.supportLo)) && !any(greaterThan(uvw, r.supportHi));
}

// Also challenge the guard with contracted arithmetic and a double-precision
// reference. These models use the same lattice and admission rule.
static bool admittedFma(const Ray& r, int index) {
    const float distance = std::fma(float(index) + r.jitter, r.step, r.start);
    vec3 position;
    for (int axis = 0; axis < 3; ++axis)
        position[axis] = std::fma(r.rd[axis], distance, r.ro[axis]);
    const vec3 uvw = (position - r.lo) / (r.hi - r.lo);
    return !any(lessThan(uvw, r.supportLo)) && !any(greaterThan(uvw, r.supportHi));
}
static bool admittedDouble(const Ray& r, int index) {
    const double distance = double(r.start) + (double(index) + double(r.jitter)) * double(r.step);
    for (int axis = 0; axis < 3; ++axis) {
        const double position = double(r.ro[axis]) + double(r.rd[axis]) * distance;
        const double uvw = (position - double(r.lo[axis])) / (double(r.hi[axis]) - double(r.lo[axis]));
        if (uvw < double(r.supportLo[axis]) || uvw > double(r.supportHi[axis])) return false;
    }
    return true;
}

static std::uint64_t cases = 0, rejections = 0, avoidedChecks = 0;
static bool check(const Ray& r, std::string_view group) {
    ++cases;
    if (!rejected(r)) return true;
    ++rejections;
    for (int i = 0; i < r.count; ++i) {
        if (admitted(r, i) || admittedFma(r, i) || admittedDouble(r, i)) {
            std::cerr << "false rejection in " << group << " at sample " << i
                      << " of " << r.count << "\n";
            return false;
        }
    }
    avoidedChecks += static_cast<unsigned>(r.count);
    return true;
}
static bool mustFallback(const Ray& r, std::string_view group) {
    ++cases;
    if (!rejected(r)) return true;
    std::cerr << "expected fallback: " << group << '\n';
    return false;
}
static float uniform(std::mt19937& gen, float low, float high) {
    return std::uniform_real_distribution<float>(low, high)(gen);
}
static vec3 randomVec(std::mt19937& gen, float low, float high) {
    return vec3(uniform(gen, low, high), uniform(gen, low, high), uniform(gen, low, high));
}
int main() {
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float maxf = std::numeric_limits<float>::max();
    const Ray base{vec3(0.0f, 0.1f, 0.5f), vec3(1.0f, 0.0f, 0.0f),
                   vec3(0.0f), vec3(1.0f), 0.0f, 1.0f / 64.0f, 64, 0.5f,
                   vec3(0.25f), vec3(0.75f)};
    // Clearly dry parallel and depth-clipped rays should actually be reduced.
    for (int axis = 0; axis < 3; ++axis) for (int side : {-1, 1}) {
        Ray r = base;
        r.rd[axis] = 0.0f;
        r.ro[axis] = side < 0 ? -0.25f : 1.25f;
        if (!check(r, "dry parallel") || !rejected(r)) {
            std::cerr << "obvious dry ray was not rejected\n"; return 1;
        }
    }
    // Exercise every face and points on both sides of the conservative margin,
    // including samples exactly on the original accepted support boundary.
    for (int axis = 0; axis < 3; ++axis) for (int side : {-1, 1}) {
        const float boundary = side < 0 ? base.supportLo[axis] : base.supportHi[axis];
        for (float delta : {-0.00101f, -0.001f, -0.00099f, -1e-6f, 0.0f,
                             1e-6f, 0.00099f, 0.001f, 0.00101f}) {
            for (int n : {8, 32, 128}) for (float jitter : {0.0f, 0.5f, 1.0f}) {
                Ray r = base; r.ro = vec3(0.5f); r.rd = vec3(0.0f);
                r.ro[axis] = boundary + delta; r.count = n; r.jitter = jitter;
                if (!check(r, "support faces")) return 1;
            }
        }
    }
    // Expanded edge bounds implement clamping: no outside-domain coordinate may
    // be culled on that axis when the original support reaches the edge.
    for (int axis = 0; axis < 3; ++axis) for (int side : {-1, 1}) {
        Ray r = base; r.ro = vec3(0.5f); r.rd = vec3(0.0f);
        r.ro[axis] = side < 0 ? -0.5f : 1.5f;
        if (side < 0) r.supportLo[axis] = -maxf; else r.supportHi[axis] = maxf;
        if (!check(r, "clamped edge") || rejected(r)) {
            std::cerr << "clamped edge rejected\n"; return 1;
        }
    }
    // Deliberately unknown or unsafe data must keep the full path.
    for (float invalid : {nan, inf, -inf}) {
        for (int axis = 0; axis < 3; ++axis) for (int field = 0; field < 6; ++field) {
            Ray r = base;
            vec3* fields[] = {&r.ro, &r.rd, &r.lo, &r.hi, &r.supportLo, &r.supportHi};
            (*fields[field])[axis] = invalid;
            if (!mustFallback(r, "nonfinite vector")) return 1;
        }
        for (int field = 0; field < 3; ++field) {
            Ray r = base;
            float* fields[] = {&r.start, &r.step, &r.jitter}; *fields[field] = invalid;
            if (!mustFallback(r, "nonfinite scalar")) return 1;
        }
    }
    for (int axis = 0; axis < 3; ++axis) {
        for (float extent : {0.0f, -1.0f, 1e-21f}) {
            Ray r = base; r.lo[axis] = 0.0f; r.hi[axis] = extent;
            if (!mustFallback(r, "invalid extent")) return 1;
        }
        Ray r = base; r.ro[axis] = 1000.0f;
        if (!mustFallback(r, "large world cancellation")) return 1;
    }
    for (int count : {-1, 0, 7, 129, 1000}) {
        Ray r = base; r.count = count;
        if (!mustFallback(r, "step count")) return 1;
    }
    for (float jitter : {-0.01f, 1.01f}) {
        Ray r = base; r.jitter = jitter;
        if (!mustFallback(r, "jitter")) return 1;
    }
    { Ray r = base; r.step = 0.0f; if (!mustFallback(r, "zero step")) return 1; }
    { Ray r = base; r.start = -1.0f; if (!mustFallback(r, "negative start")) return 1; }
    { Ray r = base; r.step = maxf; if (!mustFallback(r, "distance overflow")) return 1; }

    std::mt19937 gen(0x59a76e2u);
    for (int k = 0; k < 60000; ++k) {
        Ray r = base;
        // Independent extents and translations expose normalized-space and
        // cancellation mistakes. Alternate interior, exterior and tiny rays.
        const bool extreme = k >= 45000;
        const float scale = extreme ? std::pow(10.0f, uniform(gen, -18.0f, 18.0f)) : 1.0f;
        vec3 extent = randomVec(gen, 0.1f, 4.0f) * scale;
        r.lo = randomVec(gen, -2.0f, 2.0f) * scale;
        r.hi = r.lo + extent;
        r.ro = r.lo + randomVec(gen, -1.0f, 2.0f) * extent;
        r.rd = randomVec(gen, -2.0f, 2.0f) * scale;
        if (k % 7 == 0) r.rd[k % 3] = 0.0f;
        if (k % 11 == 0) r.rd[k % 3] = scale * 1e-12f;
        r.start = uniform(gen, 0.0f, 2.0f);
        r.step = uniform(gen, 0.000001f, 0.2f);
        if (k % 17 == 0) r.step = std::numeric_limits<float>::denorm_min();
        r.count = std::uniform_int_distribution<int>(8, 128)(gen);
        r.jitter = k % 9 == 0 ? 0.0f : k % 9 == 1 ? 1.0f : uniform(gen, 0.0f, 1.0f);
        r.supportLo = randomVec(gen, 0.0f, 0.65f);
        r.supportHi = r.supportLo + randomVec(gen, 0.0f, 1.0f) * (vec3(1.0f) - r.supportLo);
        if (k % 13 == 0) r.supportLo[k % 3] = -maxf;
        if (k % 19 == 0) r.supportHi[k % 3] = maxf;
        if (!check(r, extreme ? "random extreme" : "random normal")) return 1;
    }
    if (rejections < 1000 || avoidedChecks < 10000) {
        std::cerr << "insufficient dry-ray coverage\n"; return 1;
    }
    std::cout << "Checked " << cases << " rays; " << rejections
              << " dry rays avoided " << avoidedChecks << " per-sample support checks\n";
}
