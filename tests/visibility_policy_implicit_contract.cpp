// Windowless check of the actual shared GLSL helper and its implicit-hit use.
// Build from the project root with a C++20 compiler; no renderer is needed.
#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include "mgfx/DrawFeatures.h"

using uint = std::uint32_t;
struct vec4 { float x, y, z, w; };
using std::min;
float uintBitsToFloat(uint value) { return std::bit_cast<float>(value); }
uint floatBitsToUint(float value) { return std::bit_cast<uint>(value); }
#include "../mGFX/shaders/lib/mesh_visibility.glsl"

namespace {
void expect(bool value, const char* why) {
    if (!value) throw std::runtime_error(why);
}
bool same(vec4 a, vec4 b) {
    return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
}
}

int main(int argc, char** argv) try {
    const std::filesystem::path root = argc > 1 ? argv[1] : ".";
    std::ifstream in(root / "mGFX/shaders/implicit_gbuffer.frag");
    expect(bool(in), "implicit shader unavailable; supply the project root");
    std::string source{std::istreambuf_iterator<char>(in), {}};
    source.erase(std::remove_if(source.begin(), source.end(), [](unsigned char c) {
        return std::isspace(c) != 0;
    }), source.end());
    expect(source.find("#include\"lib/mesh_visibility.glsl\"") != std::string::npos &&
           source.find("vec4clipPos=applyMeshVisibility(view.viewProjection*vec4(hitPos,1.0),pc.featureFlags);") != std::string::npos &&
           source.find("gl_FragDepth=clamp(clipPos.z/max(clipPos.w,EPS),0.0,1.0);") != std::string::npos,
           "implicit hit no longer uses the shared visibility projection");

    // Match the public feature word while testing the compiled GLSL helper.
    const uint alwaysRender = mgfx::encodeDrawVisibility(mgfx::VisibilityPolicy::AlwaysRender);
    const vec4 farHit{.25f, -.5f, 101.0f, 100.0f};
    expect(same(applyMeshVisibility(farHit, 0), farHit), "normal far hit changed");
    const auto marked = applyMeshVisibility(farHit, alwaysRender);
    const float farDepth = marked.z / marked.w;
    expect(marked.x == farHit.x && marked.y == farHit.y && marked.w == farHit.w &&
           farDepth < 1.0f && farDepth > .75f,
           "far hit must survive clear depth while retaining foreground occlusion");
    for (const vec4 hit : {vec4{.25f, -.5f, -.1f, 1.0f},
                           vec4{.25f, -.5f, .5f, 1.0f},
                           vec4{.25f, -.5f, 2.0f, -1.0f}}) {
        expect(same(applyMeshVisibility(hit, alwaysRender), hit),
               "near, ordinary or non-positive-W hit changed");
    }
    std::cout << "visibility_policy_implicit_contract: OK\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
}
