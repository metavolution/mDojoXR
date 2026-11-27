#!/usr/bin/env python3
"""Check production bleach GLSL against independent scalar double references."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
GLM = os.environ.get('MGFX_TEST_GLM_INCLUDE', str(ROOT / 'build/mgfx-core-system/_deps/glm-src'))


def host_glsl(path):
    # GLSL decimal literals are float; C++ defaults them to double.
    return re.sub(r'(?<![\w.])(\d+\.\d+)(?![\w.])', r'\1f', path.read_text())


shader = host_glsl(ROOT / 'mGFX/shaders/lib/postfx_bleachbypass.glsl')
donor = host_glsl(ROOT / 'mGFX-experimental/shaders/lib/postfx_bleachbypass.glsl')
donor = donor.replace('applyBleachBypass(', 'donorBleachBypass(')
fixture = r'''
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <glm/glm.hpp>
using glm::vec3;
using glm::clamp;
using glm::dot;
using glm::mix;
// PRODUCTION_GLSL
// DONOR_GLSL

using Color = std::array<double, 3>;
constexpr Color weights{0.2126, 0.7152, 0.0722};
double luma(const Color& c) {
    return weights[0]*c[0] + weights[1]*c[1] + weights[2]*c[2];
}
Color reference(const Color& c, double strength, bool variantB) {
    if (strength <= 0.0) return c;
    double y = luma(c);
    double t = std::clamp(y, 0.0, 1.0);
    double contrast = t*t*(3.0 - 2.0*t);
    Color out{};
    for (int i = 0; i < 3; ++i) {
        double target = variantB ? contrast + 0.5*(c[i] - y)
            : (y < 0.5 ? 2.0*y*c[i] : 1.0 - 2.0*(1.0-y)*(1.0-c[i]));
        out[i] = (1.0-strength)*c[i] + strength*target;
    }
    return out;
}
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
void close(double actual, double expected, const char* message) {
    require(std::abs(actual - expected) <= 2e-6 * (1.0 + std::abs(expected)), message);
}
Color asDouble(vec3 c) { return {c.r, c.g, c.b}; }
int main() {
    const std::array<vec3, 7> colors{vec3(0.0f), vec3(0.25f), vec3(0.5f),
        vec3(1.0f), vec3(0.1f, 0.4f, 0.8f), vec3(0.9f, 0.3f, 0.05f),
        vec3(1.4f, 1.2f, 0.8f)};
    bool different = false;
    for (vec3 c : colors) for (float s : {0.0f, 0.25f, 1.0f, 2.0f}) {
        vec3 a = applyBleachBypass(c, s), b = applyBleachBypassLumaChroma(c, s);
        vec3 donor = donorBleachBypass(c, s);
        Color input = asDouble(c), ar = reference(input, s, false), br = reference(input, s, true);
        for (int i = 0; i < 3; ++i) {
            close(a[i], ar[i], "A reference mismatch");
            close(b[i], br[i], "B reference mismatch");
            require(a[i] == donor[i], "A diverged from donor");
            if (s == 0.0f) require(a[i] == c[i] && b[i] == c[i], "zero identity");
            if (std::abs(a[i] - b[i]) > 0.01f) different = true;
        }
        const Color actual = asDouble(b);
        const double y = luma(input), t = std::clamp(y, 0.0, 1.0);
        const double expectedY = (1.0-s)*y + s*t*t*(3.0-2.0*t);
        close(luma(actual), expectedY, "B luminance contract");
        for (int i = 0; i < 3; ++i)
            close(actual[i] - luma(actual), (1.0-0.5*s)*(input[i]-y), "B chroma contract");
    }
    require(different, "A and B should produce meaningfully different results");
    vec3 c(0.1f, 0.4f, 0.8f);
    require(applyBleachBypass(c, -1.0f) == c && applyBleachBypassLumaChroma(c, -1.0f) == c,
            "negative strength identity");
    float previous = -1.0f;
    for (int i = 0; i <= 1000; ++i) {
        float value = float(i)/1000.0f;
        vec3 b = applyBleachBypassLumaChroma(vec3(value), 1.0f);
        require(b.r >= previous && std::abs(b.r-b.g) < 1e-6f && std::abs(b.r-b.b) < 1e-6f,
                "B grayscale monotonicity");
        previous = b.r;
    }
    std::cout << "PASS actual bleach GLSL: donor parity, references, identity, difference, luma/chroma, monotonicity\n";
}
'''
for marker, source in (('// PRODUCTION_GLSL', shader), ('// DONOR_GLSL', donor)):
    if fixture.count(marker) != 1:
        raise RuntimeError(f'missing or ambiguous marker: {marker}')
    fixture = fixture.replace(marker, source)
cxx = shlex.split(os.environ.get('CXX', 'c++'))
if not cxx:
    raise RuntimeError('CXX is empty')
with tempfile.TemporaryDirectory(prefix='mgfx-bleach-') as tmp:
    source, binary = Path(tmp) / 'bleach.cpp', Path(tmp) / 'bleach'
    source.write_text(fixture)
    subprocess.run(cxx + ['-std=c++23', '-Wall', '-Wextra', '-pedantic', '-I', GLM,
                          str(source), '-o', str(binary)], check=True, timeout=120)
    subprocess.run([str(binary)], check=True, timeout=30)
