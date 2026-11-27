#!/usr/bin/env python3
"""Execute both actual color-vision GLSL variants in a C++/GLM adapter."""
import os
from pathlib import Path
import re
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]
SCRATCH = ROOT / '.work/post-colorvision'
GLM = os.environ.get('MGFX_TEST_GLM_INCLUDE', str(ROOT / 'build/mgfx-core-system/_deps/glm-src'))
shader = (ROOT / 'mGFX/shaders/lib/postfx_colorblind.glsl').read_text()
shader = re.sub(r'(?<![\w.])(\d+\.\d+)(?![\w.])', r'\1f', shader)
fixture = r'''
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <glm/glm.hpp>
using glm::vec3;
using glm::mat3;
using glm::clamp;
using glm::mix;
using std::isinf;
using std::isnan;
using std::pow;

// COLORVISION_GLSL_BODY

void require(bool value) {
    if (!value) throw std::runtime_error("color-vision GLSL check failed");
}
bool near(float a, float b, float tolerance = 0.00005f) {
    return std::abs(a - b) <= tolerance * std::max(1.0f, std::abs(b));
}
void nearVec(vec3 a, vec3 b) {
    require(near(a.x, b.x) && near(a.y, b.y) && near(a.z, b.z));
}

// Independent row-wise arithmetic; GLSL mat3 constructors use columns.
std::array<double, 3> matrixReference(std::array<double, 3> c, int type) {
    const auto [r, g, b] = c;
    if (type == 1) return {0.56667*r + 0.43333*g, 0.55833*r + 0.44167*g, 0.24167*g + 0.75833*b};
    if (type == 2) return {0.625*r + 0.375*g, 0.7*r + 0.3*g, 0.3*g + 0.7*b};
    return {0.95*r + 0.05*g, 0.43333*g + 0.56667*b, 0.475*g + 0.525*b};
}
double encodeReference(double x) {
    return x <= 0.0031308 ? 12.92*x : 1.055*std::pow(x, 1.0/2.4) - 0.055;
}
double decodeReference(double x) {
    return x <= 0.04045 ? x/12.92 : std::pow((x + 0.055)/1.055, 2.4);
}
vec3 reference(vec3 color, int type, float strength, bool display) {
    std::array<double, 3> original{color.x, color.y, color.z};
    auto input = original;
    if (display) for (auto& x : input) x = encodeReference(std::clamp(x, 0.0, 1.0));
    auto result = matrixReference(input, type);
    if (display) for (auto& x : result) x = decodeReference(std::clamp(x, 0.0, 1.0));
    const double amount = std::clamp(double(strength), 0.0, 1.0);
    return vec3(original[0] * (1.0 - amount) + result[0] * amount,
                original[1] * (1.0 - amount) + result[1] * amount,
                original[2] * (1.0 - amount) + result[2] * amount);
}

int main() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const std::array palette{
        vec3(0.0f), vec3(1.0f), vec3(0.18f), vec3(0.5f),
        vec3(1,0,0), vec3(0,1,0), vec3(0,0,1),
        vec3(0.2f,0.7f,0.9f), vec3(4.0f,0.5f,2.0f), vec3(-0.25f,0.5f,1.5f)};
    for (int type : {1,2,3}) for (vec3 color : palette) {
        for (float strength : {0.01f, 0.5f, 1.0f, 4.0f}) {
            const vec3 actual = applyColorBlindness(color, type, strength);
            nearVec(actual, reference(color, type, strength, MGFX_POST_COLORVISION_DISPLAY != 0));
            require(std::isfinite(actual.x) && std::isfinite(actual.y) && std::isfinite(actual.z));
            if (color.x >= 0 && color.y >= 0 && color.z >= 0)
                require(actual.x >= 0 && actual.y >= 0 && actual.z >= 0);
        }
        require(applyColorBlindness(color, type, 2.0f) == applyColorBlindness(color, type, 1.0f));
        for (float strength : {0.0f, -1.0f, inf, -inf, nan})
            require(applyColorBlindness(color, type, strength) == color);
    }
    const vec3 color(0.3f, 0.7f, 0.2f);
    for (int type : {-1, 0, 4, 123}) require(applyColorBlindness(color, type, 1.0f) == color);
    const vec3 invalid(nan, inf, 0.5f);
    vec3 bypass = applyColorBlindness(invalid, 0, 1.0f);
    require(std::isnan(bypass.x) && std::isinf(bypass.y) && bypass.z == invalid.z);
    bypass = applyColorBlindness(invalid, 1, nan);
    require(std::isnan(bypass.x) && std::isinf(bypass.y) && bypass.z == invalid.z);
    for (int type : {1,2,3}) {
        const vec3 actual = applyColorBlindness(invalid, type, 0.5f);
        require(std::isfinite(actual.x) && std::isfinite(actual.y) && std::isfinite(actual.z));
        nearVec(actual, reference(vec3(0.0f, 0.0f, 0.5f), type, 0.5f,
                                  MGFX_POST_COLORVISION_DISPLAY != 0));
    }
    const vec3 red(1,0,0);
    const vec3 linear = reference(red, 1, 1.0f, false);
    const vec3 display = reference(red, 1, 1.0f, true);
    require(std::abs(linear.x - display.x) > 0.1f);
    nearVec(applyColorBlindness(red, 1, 1.0f),
            MGFX_POST_COLORVISION_DISPLAY ? display : linear);
#if MGFX_POST_COLORVISION_DISPLAY
    // Pin both branches immediately around each actual transfer breakpoint.
    for (float x : {std::nextafter(0.0031308f, 0.0f), 0.0031308f,
                    std::nextafter(0.0031308f, 1.0f)})
        require(near(colorVisionEncode(x), float(encodeReference(x)), 0.0000001f));
    for (float x : {std::nextafter(0.04045f, 0.0f), 0.04045f,
                    std::nextafter(0.04045f, 1.0f)})
        require(near(colorVisionDecode(x), float(decodeReference(x)), 0.0000001f));
    // At full strength display-domain matrix results are in display gamut.
    const vec3 hdr = applyColorBlindness(vec3(4.0f, 0.5f, 2.0f), 2, 1.0f);
    require(hdr.x >= 0 && hdr.x <= 1 && hdr.y >= 0 && hdr.y <= 1 && hdr.z >= 0 && hdr.z <= 1);
#endif
}
'''
marker = '// COLORVISION_GLSL_BODY'
if fixture.count(marker) != 1:
    raise RuntimeError('color-vision adapter marker is missing or ambiguous')
SCRATCH.mkdir(parents=True, exist_ok=True)
source = SCRATCH / 'policy.cpp'
source.write_text(fixture.replace(marker, shader))
cxx = shlex.split(os.environ.get('CXX', 'c++'))
if not cxx:
    raise RuntimeError('CXX is empty')
for display in (0, 1):
    binary = SCRATCH / f'policy-{display}'
    subprocess.run(cxx + ['-std=c++23', '-Wall', '-Wextra', '-pedantic', '-I', GLM,
                          f'-DMGFX_POST_COLORVISION_DISPLAY={display}', str(source),
                          '-o', str(binary)], check=True, timeout=120)
    subprocess.run([str(binary)], check=True, timeout=30)
print('PASS actual color-vision GLSL host adapters: linear and display')
