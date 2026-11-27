#include "mgfx/pbr/Tonemap.h"

#include <algorithm>
#include <cmath>
#include <iostream>

namespace {
using mgfx::math::vec3;
using mgfx::pbr::TonemapCurve;

bool close(vec3 actual, vec3 expected, float epsilon = 8.0e-5f) {
    return glm::all(glm::lessThanEqual(glm::abs(actual - expected), vec3(epsilon)));
}

bool bounded(vec3 value) {
    return std::isfinite(value.r) && std::isfinite(value.g) && std::isfinite(value.b)
        && glm::all(glm::greaterThanEqual(value, vec3(0.0f)))
        && glm::all(glm::lessThanEqual(value, vec3(1.0f)));
}
} // namespace

int main() {
    using namespace mgfx::pbr;
    static_assert(static_cast<int>(TonemapCurve::AGX) == 5);
    static_assert(static_cast<int>(TonemapCurve::PBRNeutral) == 6);
    static_assert(static_cast<int>(TonemapCurve::AGXPunchy) == 7);
    static_assert(static_cast<int>(TonemapCurve::AGX_Full) == 8);
    static_assert(kTonemapCurveCount == 9);

    // Production Hejl writes linear values before the common sRGB encoding.
    if (!close(toneMapHejl(vec3(0.18f)), vec3(0.225399713f)) ||
        !close(toneMapHejl(vec3(1.0f)), vec3(0.683541801f))) {
        std::cerr << "Hejl linear-output reference mismatch\n";
        return 8;
    }

    // Independent double-precision reference values for the production ID 5
    // sigmoid and the Rec.709/Rec.2020 matrix-based punchy look. These detect
    // mistaken dispatch, missing linearization and transposed matrices.
    struct Reference { vec3 input, agx, punchy; };
    const Reference references[] = {
        {{0.000000000f, 0.000000000f, 0.000000000f}, {0.000000000f, 0.000000000f, 0.000000000f}, {0.000000000f, 0.000000000f, 0.000000000f}},
        {{0.180000000f, 0.180000000f, 0.180000000f}, {0.496730567f, 0.496730567f, 0.496730567f}, {0.125186983f, 0.125149050f, 0.125155233f}},
        {{1.000000000f, 1.000000000f, 1.000000000f}, {0.786855708f, 0.786855708f, 0.786855708f}, {0.490761311f, 0.490662183f, 0.490649943f}},
        {{10.000000000f, 0.100000000f, 0.010000000f}, {0.979412155f, 0.393047642f, 0.097703291f}, {1.000000000f, 0.485012188f, 0.319396145f}},
        {{0.010000000f, 10.000000000f, 0.100000000f}, {0.097703291f, 0.979412155f, 0.393047642f}, {0.693582301f, 0.972646503f, 0.493675339f}},
        {{0.100000000f, 0.010000000f, 10.000000000f}, {0.393047642f, 0.097703291f, 0.979412155f}, {0.308638135f, 0.514972877f, 1.000000000f}},
        {{100.000000000f, 10.000000000f, 1.000000000f}, {0.998580000f, 0.979412155f, 0.786855708f}, {1.000000000f, 0.998175190f, 0.921074223f}},
    };
    for (const auto& r : references) {
        if (!close(toneMap(r.input, TonemapCurve::AGX), r.agx)
            || !close(toneMap(r.input, TonemapCurve::AGXPunchy), r.punchy)) {
            std::cerr << "AgX reference vector mismatch\n";
            return 1;
        }
    }

    // Khronos' low-signal compensation and the continuous shoulder boundary.
    if (!close(toneMapPBRNeutral(vec3(0.04f)), vec3(0.01f))
        || !close(toneMapPBRNeutral(vec3(0.2f, 0.4f, 0.6f)), vec3(0.16f, 0.36f, 0.56f))
        || !close(toneMapPBRNeutral(vec3(0.8f)), vec3(0.76f))
        || !close(toneMapPBRNeutral(vec3(0.8f - 1.0e-5f)),
                  toneMapPBRNeutral(vec3(0.8f + 1.0e-5f)), 3.0e-5f)) {
        std::cerr << "PBR Neutral compensation/shoulder mismatch\n";
        return 2;
    }

    for (auto curve : {TonemapCurve::AGX, TonemapCurve::PBRNeutral, TonemapCurve::AGXPunchy, TonemapCurve::AGX_Full}) {
        if (!close(toneMap(vec3(0.0f), curve), vec3(0.0f))) return 3;
        vec3 previous(0.0f);
        for (int i = 0; i <= 1000; ++i) {
            float intensity = std::pow(2.0f, -20.0f + float(i) * 36.0f / 1000.0f);
            vec3 current = toneMap(vec3(intensity), curve);
            if (!bounded(current) || glm::any(glm::lessThan(current + vec3(2.0e-5f), previous))) {
                std::cerr << "Nonfinite/unbounded/nonmonotone gray ramp\n";
                return 4;
            }
            previous = current;
        }
        for (vec3 input : {vec3(65504.0f, 0.0f, 0.0f), vec3(0.0f, 65504.0f, 0.0f),
                           vec3(0.0f, 0.0f, 65504.0f), vec3(-1.0f)}) {
            if (!bounded(toneMap(input, curve))) return 5;
        }
    }
    // Every declared ID must dispatch to its namesake, including the safe
    // ACES fallback for invalid IDs. Distinct positive RGB exposes mixups.
    const vec3 sample(0.18f, 0.7f, 4.0f);
    const vec3 expected[] = {toneMapLinear(sample), toneMapReinhard(sample),
        toneMapHejl(sample), toneMapUncharted2(sample), toneMapACES(sample),
        toneMapAGX(sample), toneMapPBRNeutral(sample), toneMapAGXPunchy(sample),
        toneMapAGXFull(sample)};
    for (int id = 0; id < kTonemapCurveCount; ++id) {
        if (!close(toneMap(sample, static_cast<TonemapCurve>(id)), expected[id])) return 6;
    }
    if (!close(toneMap(sample, static_cast<TonemapCurve>(-1)), expected[4]) ||
        !close(toneMap(sample, static_cast<TonemapCurve>(9)), expected[4])) return 7;
    std::cout << "Post tone-map reference vectors and radiance-domain contracts passed\n";
}
