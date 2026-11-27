// CPU execution of the production shader body, with independent rational-footprint checks.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <glm/glm.hpp>

using glm::ivec2; using glm::vec2; using glm::vec4;
using glm::all; using glm::equal; using glm::max;
using std::isinf; using std::isnan;

struct Image { ivec2 size{}; std::vector<float> values; };
static Image inDepth, outDepth;
static bool useGatherReduction;
struct Invocation { unsigned x, y, z; };
static Invocation gl_GlobalInvocationID{};
struct Push { vec2 invOutResolution{}; };
[[maybe_unused]] static Push pc;
static int fetches, gathers, stores;
static std::vector<std::pair<int, int>> sampled;

static ivec2 imageSize(const Image& image) { return image.size; }
static ivec2 textureSize(const Image& image, int lod) {
    if (lod != 0) throw std::runtime_error("unexpected texture LOD");
    return image.size;
}
static float sample(const Image& image, int x, int y) {
    if (x < 0 || y < 0 || x >= image.size.x || y >= image.size.y)
        throw std::runtime_error("out-of-range input sample");
    sampled.emplace_back(x, y);
    return image.values.at(static_cast<size_t>(y) * static_cast<size_t>(image.size.x) + static_cast<size_t>(x));
}
static vec4 texelFetch(const Image& image, ivec2 pos, int lod) {
    if (lod != 0) throw std::runtime_error("unexpected texel LOD");
    ++fetches;
    return vec4(sample(image, pos.x, pos.y), 0, 0, 0);
}
static vec4 textureGather(const Image& image, vec2 uv, int component) {
    if (component != 0) throw std::runtime_error("unexpected gather component");
    ++gathers;
    // Normalized gather coordinate: the lower texel is floor(uv * size - 0.5).
    int x = static_cast<int>(std::floor(uv.x * static_cast<float>(image.size.x) - 0.5f));
    int y = static_cast<int>(std::floor(uv.y * static_cast<float>(image.size.y) - 0.5f));
    return vec4(sample(image, x, y + 1), sample(image, x + 1, y + 1),
                sample(image, x + 1, y), sample(image, x, y));
}
static void imageStore(Image& image, ivec2 pos, vec4 value) {
    ++stores;
    image.values.at(static_cast<size_t>(pos.y) * static_cast<size_t>(image.size.x) + static_cast<size_t>(pos.x)) = value.r;
}

#include "hzb_shader.inc"

static void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
static void run_case(int iw, int ih, int ow, int oh, const std::vector<float>& values, bool gather) {
    inDepth = {ivec2(iw, ih), values};
    outDepth = {ivec2(ow, oh), std::vector<float>(static_cast<size_t>(ow) * static_cast<size_t>(oh), -999.0f)};
    useGatherReduction = gather;
    pc.invOutResolution = vec2(1.0f / static_cast<float>(ow), 1.0f / static_cast<float>(oh));
    for (int y = 0; y < oh; ++y) for (int x = 0; x < ow; ++x) {
        gl_GlobalInvocationID = {static_cast<unsigned>(x), static_cast<unsigned>(y), 0};
        fetches = gathers = stores = 0; sampled.clear();
        shaderMain();
        // Different arithmetic from shader: exact interval intersections in 64 bits.
        auto first = [](int p, int in, int out) { return static_cast<int>(int64_t(p) * in / out); };
        auto end = [](int p, int in, int out) { return static_cast<int>((int64_t(p + 1) * in + out - 1) / out); };
        int x0 = first(x, iw, ow), x1 = end(x, iw, ow);
        int y0 = first(y, ih, oh), y1 = end(y, ih, oh);
        float expected = 0.0f;
        std::vector<std::pair<int, int>> footprint;
        for (int sy = y0; sy < y1; ++sy) for (int sx = x0; sx < x1; ++sx) {
            footprint.emplace_back(sx, sy);
            float depth = values.at(static_cast<size_t>(sy) * static_cast<size_t>(iw) + static_cast<size_t>(sx));
            expected = std::max(expected, std::isfinite(depth) ? depth : 1.0f);
        }
        std::sort(footprint.begin(), footprint.end()); std::sort(sampled.begin(), sampled.end());
        std::string context = std::to_string(iw) + "x" + std::to_string(ih) + " -> " + std::to_string(ow) + "x" + std::to_string(oh) + " at " + std::to_string(x) + "," + std::to_string(y) + (gather ? " gather" : " scalar");
        require(sampled == footprint, context + " wrong sampled footprint");
        require(stores == 1 && outDepth.values.at(static_cast<size_t>(y) * static_cast<size_t>(ow) + static_cast<size_t>(x)) == expected, context + " wrong value/store");
        if (iw == ow && ih == oh)
            require(fetches == 1 && gathers == 0, context + " copy must use one fetch");
        if (iw == 2 * ow && ih == 2 * oh)
            require(gather ? (fetches == 0 && gathers == 1) : (fetches == 4 && gathers == 0), context + " 2x2 access count");
    }
    for (auto pos : {Invocation{static_cast<unsigned>(ow), 0, 0}, Invocation{0, static_cast<unsigned>(oh), 0}}) {
        gl_GlobalInvocationID = pos; fetches = gathers = stores = 0; sampled.clear();
        shaderMain();
        require(fetches == 0 && gathers == 0 && stores == 0, "out-of-range invocation accessed image");
    }
}
int main() {
    try {
        struct Shape { int iw, ih, ow, oh; };
        const std::vector<Shape> shapes = {{1,1,1,1}, {7,5,7,5}, {16,8,16,8}, {2,2,1,1}, {16,8,8,4}, {8,16,4,8}, {5,1,2,1}, {1,5,1,2}, {5,3,2,1}, {3,5,1,2}, {7,4,3,2}, {4,7,2,3}, {1,16,1,8}, {16,1,8,1}, {3,3,1,1}, {31,18,15,9}, {64,32,32,16}};
        size_t cases = 0;
        for (const auto& s : shapes) {
            const size_t n = static_cast<size_t>(s.iw) * static_cast<size_t>(s.ih);
            std::vector<float> data(n);
            for (size_t i = 0; i < n; ++i) data[i] = static_cast<float>((i * 37 + 11) % 101) / 100.0f;
            for (int variant = 0; variant < 3; ++variant) {
                auto input = data;
                if (variant == 1) {
                    for (size_t i = 0; i < n; ++i) input[i] = -static_cast<float>(i + 1) * 1000.0f;
                    input[n / 2] = std::numeric_limits<float>::quiet_NaN();
                    input[n / 3] = std::numeric_limits<float>::infinity();
                    input[n - 1] = -std::numeric_limits<float>::infinity();
                } else if (variant == 2) {
                    std::fill(input.begin(), input.end(), -std::numeric_limits<float>::max());
                }
                for (bool gather : {false, true}) { run_case(s.iw, s.ih, s.ow, s.oh, input, gather); ++cases; }
            }
            // Each position can independently determine the maximum, exposing lost overlap.
            if (n <= 35) for (size_t i = 0; i < n; ++i) {
                std::vector<float> input(n, 0.125f); input[i] = 1.0f;
                for (bool gather : {false, true}) { run_case(s.iw, s.ih, s.ow, s.oh, input, gather); ++cases; }
            }
        }
        // Exercise each gather component and copy independently with every nonfinite value.
        for (float unknown : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()}) {
            for (size_t i = 0; i < 4; ++i) {
                std::vector<float> input(4, 0.125f); input[i] = unknown;
                for (bool gather : {false, true}) {
                    run_case(2, 2, 1, 1, input, gather);
                    run_case(2, 2, 2, 2, input, gather);
                    cases += 2;
                }
            }
        }
        std::cout << "PASS: " << cases << " image cases, both specialization values, exact footprints and fast-path access counts\n";
    } catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
}
