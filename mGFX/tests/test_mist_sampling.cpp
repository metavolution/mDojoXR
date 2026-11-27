// Execute the production GLSL sampling helpers with an instrumented texelFetch.
// The independent weighted-corner oracle covers the interleaved float4 layout.
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>

using glm::ivec3;
using glm::vec3;
using glm::vec4;
using glm::clamp;
using glm::floor;
using glm::fract;
using glm::min;
using glm::mix;

namespace {
constexpr ivec3 logicalSize(4, 3, 2);
struct Image {
    std::array<vec4, 4 * 3 * 2 * 2> texels{};
    int fetches = 0;
} volumeTex;
ivec3 textureSize(Image&, int) { return {logicalSize.x * 2, logicalSize.y, logicalSize.z}; }
vec4 texelFetch(Image& image, ivec3 coord, int) {
    const ivec3 physicalSize = textureSize(image, 0);
    if (coord.x < 0 || coord.y < 0 || coord.z < 0 || coord.x >= physicalSize.x ||
        coord.y >= physicalSize.y || coord.z >= physicalSize.z) std::abort();
    ++image.fetches;
    return image.texels[coord.x + physicalSize.x * (coord.y + physicalSize.y * coord.z)];
}

}
#include "../shaders/lib/mist_sampling.glsl"

namespace {
vec4 oracle(vec3 uvw, int channel) {
    const vec3 p = clamp(uvw, vec3(0), vec3(1)) * vec3(logicalSize - ivec3(1));
    const ivec3 lo = ivec3(floor(p));
    const vec3 f = p - vec3(lo);
    vec4 sum(0);
    for (int z = 0; z < 2; ++z) for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x) {
        const ivec3 c = min(lo + ivec3(x, y, z), logicalSize - ivec3(1));
        const float weight = (x ? f.x : 1 - f.x) * (y ? f.y : 1 - f.y) * (z ? f.z : 1 - f.z);
        const int index = (2 * c.x + channel) + (2 * logicalSize.x) * (c.y + logicalSize.y * c.z);
        sum += volumeTex.texels[index] * weight;
    }
    return sum;
}
bool close(vec4 a, vec4 b) { return glm::length(a - b) < 0.0001f; }
}

int main() {
    for (int z = 0; z < logicalSize.z; ++z)
        for (int y = 0; y < logicalSize.y; ++y)
            for (int x = 0; x < logicalSize.x; ++x)
                for (int channel = 0; channel < 2; ++channel) {
                    const int i = (2*x + channel) + (2*logicalSize.x) * (y + logicalSize.y*z);
                    const float v = float(1 + 3*x + 7*y + 11*z + 13*channel);
                    volumeTex.texels[i] = channel == 0 ? vec4(v, v*v, 0.3f*v, 2.0f*v)
                                                       : vec4(-v, 0.25f*v, 5.0f-v, 3.0f*v);
                }
    const std::array<vec3, 7> positions{vec3(0), vec3(1), vec3(0.13f, 0.27f, 0.63f),
        vec3(0.5f), vec3(0.95f, 0.02f, 0.4f), vec3(-0.4f, 0.9f, 1.3f), vec3(0.3333f, 0.5f, 0.7f)};
    for (const auto p : positions) {
        volumeTex.fetches = 0;
        const auto original = sampleExperimentMist(p);
        if (volumeTex.fetches != 16 || !close(original.waterMoments, oracle(p, 0)) ||
            !close(original.velocity, oracle(p, 1))) return 1;
        volumeTex.fetches = 0;
        const auto water = sampleExperimentMistChannel(p, 0);
        if (volumeTex.fetches != 8 || !close(water, oracle(p, 0)) || !close(water, original.waterMoments)) return 2;
        volumeTex.fetches = 0;
        const auto velocity = sampleExperimentMistChannel(p, 1);
        if (volumeTex.fetches != 8 || !close(velocity, oracle(p, 1)) || !close(velocity, original.velocity)) return 3;
    }
    std::puts("Interleaved water and velocity match independent interpolation; fetch counts 8 + 8");
}
