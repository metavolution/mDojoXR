// Executes the actual GLSL scalar/vector helper with GLM, without a GPU.
#include <glm/glm.hpp>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>

using glm::vec3;
using glm::any;
using glm::clamp;
using glm::dot;
using glm::length;
using glm::min;
using glm::max;
using glm::abs;
using glm::isnan;
using glm::isinf;
using std::isnan;
using std::isinf;
#include "../shaders/lib/normal_mean_filter.glsl"

// A minimal linear RGBA8 producer: average UNIT normals before quantizing,
// preserving the mean rather than renormalizing the resulting mip texel.
vec3 encodeDecodeMean(vec3 mean) {
    const auto channel = [](float value) {
        const auto byte = std::uint8_t(std::round(clamp(value * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f));
        return float(byte) * (2.0f / 255.0f) - 1.0f;
    };
    return {channel(mean.x), channel(mean.y), channel(mean.z)};
}

int main() {
    const vec3 flat = encodeDecodeMean(vec3(0, 0, 1));
    assert(normalMeanVariance(flat, 1.0f) == 0.0f);
    // Quantization of unit normals must not roughen a flat but tilted patch.
    for (int i = 0; i < 64; ++i) {
        const float angle = float(i) * 0.1f;
        const vec3 tilted(std::sin(angle), 0.0f, std::cos(angle));
        assert(normalMeanVariance(encodeDecodeMean(tilted), 1.0f) == 0.0f);
    }
    const vec3 left(-0.8f, 0.0f, 0.6f), right(0.8f, 0.0f, 0.6f);
    const vec3 mip = encodeDecodeMean((left + right) * 0.5f);
    assert(normalMeanVariance(mip, 1.0f) > 0.0f);
    assert(normalMeanVariance(mip, 0.25f) < normalMeanVariance(mip, 1.0f));
    assert(normalMeanVariance(mip, 0.0f) == 0.0f);
    assert(normalMeanVariance(mip, -1.0f) == 0.0f);
    assert(stableNormalMean(mip) == mip);

    const vec3 cancelled = encodeDecodeMean((vec3(1, 0, 0) + vec3(-1, 0, 0)) * 0.5f);
    assert(normalMeanVariance(cancelled, 1.0f) == 0.5f);
    assert(stableNormalMean(cancelled) == vec3(0, 0, 1));
    // The base and clearcoat use the same helper with independent input/scale.
    assert(normalMeanVariance(flat, 1.0f) != normalMeanVariance(mip, 1.0f));
    for (float scale : {0.0f, 0.01f, 0.5f, 1.0f, 8.0f, std::numeric_limits<float>::max()}) {
        for (vec3 mean : {flat, mip, cancelled}) {
            const float variance = normalMeanVariance(mean, scale);
            assert(std::isfinite(variance) && variance >= 0.0f && variance <= 0.5f);
            const vec3 scaled = scaledTangentNormal(stableNormalMean(mean), scale);
            assert(std::isfinite(dot(scaled, scaled)));
            assert(dot(scaled, scaled) > 0.0f);
        }
    }
    for (float scale : {0.0f, 0.25f, 1.0f, 8.0f}) {
        const vec3 expected = glm::normalize(vec3(mip.x * scale, mip.y * scale, mip.z));
        assert(length(glm::normalize(scaledTangentNormal(mip, scale)) - expected) < 1e-6f);
    }
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    assert(normalMeanVariance(vec3(nan), 1.0f) == 0.5f);
    assert(normalMeanVariance(vec3(inf), 1.0f) == 0.5f);
    assert(normalMeanVariance(flat, nan) == 0.5f);
    assert(stableNormalMean(vec3(nan)) == vec3(0, 0, 1));
    assert(stableNormalMean(vec3(inf)) == vec3(0, 0, 1));
    std::cout << "normal mean filtering: quantized flat/mip/cancellation/scale checks passed\n";
}
