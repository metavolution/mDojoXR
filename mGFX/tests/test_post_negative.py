#!/usr/bin/env python3
"""Run the actual negative GLSL helper as C++ against independent references."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / "build-slice-checks/negative-host"
GLM = Path(os.environ.get("MGFX_TEST_GLM_INCLUDE", ROOT / "build/mgfx-core-system/_deps/glm-src"))

# GLSL's decimal float literals become C++ floats; the function bodies are
# otherwise the production source, compiled once for each implementation.
FIXTURE = r'''
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <glm/glm.hpp>
using glm::vec3;
using glm::clamp;
using glm::mix;
using std::isinf;
using std::isnan;
using std::pow;

// SHADER_BODY

void require(bool value) {
    if (!value) throw std::runtime_error("negative GLSL check failed");
}
bool near(float a, double b, double tolerance = 0.000003) {
    return std::abs(double(a) - b) <= tolerance * std::max(1.0, std::abs(b));
}
bool sameBits(float a, float b) {
    return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
}
void identical(vec3 a, vec3 b) {
    require(sameBits(a.x, b.x) && sameBits(a.y, b.y) && sameBits(a.z, b.z));
}
double encode(double x) {
    return x <= 0.0031308 ? 12.92*x : 1.055*std::pow(x, 1.0/2.4) - 0.055;
}
double decode(double x) {
    return x <= 0.04045 ? x/12.92 : std::pow((x + 0.055)/1.055, 2.4);
}
double reference(double x, double amount, bool display) {
    double inverted = 1.0 - x;
    if (display) inverted = decode(1.0 - encode(std::clamp(x, 0.0, 1.0)));
    return x + std::clamp(amount, 0.0, 1.0) * (inverted - x);
}
void compare(vec3 input, float amount) {
    vec3 actual = applyColorInvert(input, amount);
    for (int i = 0; i != 3; ++i) {
        double x = std::isfinite(input[i]) ? input[i] : 0.0;
        require(std::isfinite(actual[i]));
        require(near(actual[i], reference(x, amount, MGFX_POST_COLORINVERT_DISPLAY != 0)));
    }
}
int main() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const std::array colors{
        vec3(0.0f), vec3(1.0f), vec3(0.5f), vec3(0.18f),
        vec3(0.01f, 0.2f, 0.8f), vec3(-0.25f, 0.5f, 1.5f),
        vec3(4.0f, -2.0f, 0.0031308f), vec3(nan, inf, -inf)};
    for (vec3 input : colors) {
        // Bypass must precede sanitation, preserving even NaN payloads and -0.
        for (float amount : {0.0f, -0.0f, -1.0f, nan, inf, -inf})
            identical(applyColorInvert(input, amount), input);
        for (float amount : {0.01f, 0.5f, 1.0f, 4.0f}) compare(input, amount);
        identical(applyColorInvert(input, 4.0f), applyColorInvert(input, 1.0f));
    }
    identical(applyColorInvert(vec3(-0.0f), 0.0f), vec3(-0.0f));
    for (float x : {0.0f, 1.0f})
        require(near(applyColorInvert(vec3(x), 1.0f).x, 1.0 - x));
    const double linear = reference(0.18, 1.0, false);
    const double display = reference(0.18, 1.0, true);
    require(std::abs(linear - display) > 0.1);
    require(near(applyColorInvert(vec3(0.18f), 1.0f).x,
                 MGFX_POST_COLORINVERT_DISPLAY ? display : linear));
#if MGFX_POST_COLORINVERT_DISPLAY
    for (float x : {std::nextafter(0.0031308f, 0.0f), 0.0031308f,
                    std::nextafter(0.0031308f, 1.0f)})
        require(near(colorInvertEncode(x), encode(x), 0.0000001));
    for (float x : {std::nextafter(0.04045f, 0.0f), 0.04045f,
                    std::nextafter(0.04045f, 1.0f)})
        require(near(colorInvertDecode(x), decode(x), 0.0000001));
#endif
}
'''


class NegativeHostAdapter(unittest.TestCase):
    def test_actual_glsl_in_both_modes(self):
        if not (GLM / "glm/glm.hpp").is_file():
            self.skipTest(f"GLM headers unavailable at {GLM}; set MGFX_TEST_GLM_INCLUDE")
        cxx = shlex.split(os.environ.get("CXX", "c++"))
        self.assertTrue(cxx, "CXX is empty")
        shader = (ROOT / "mGFX/shaders/lib/postfx_colorinvert.glsl").read_text()
        shader = re.sub(r"(?<![\w.])(\d+\.\d+)(?![\w.])", r"\1f", shader)
        self.assertEqual(FIXTURE.count("// SHADER_BODY"), 1)
        WORK.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=WORK) as directory:
            source = Path(directory) / "adapter.cpp"
            source.write_text(FIXTURE.replace("// SHADER_BODY", shader))
            for display in (0, 1):
                with self.subTest(display=display):
                    binary = Path(directory) / f"adapter-{display}"
                    subprocess.run(cxx + ["-std=c++23", "-Wall", "-Wextra", "-pedantic",
                                         "-I", str(GLM), f"-DMGFX_POST_COLORINVERT_DISPLAY={display}",
                                         str(source), "-o", str(binary)], check=True, timeout=120, cwd=ROOT)
                    subprocess.run([str(binary)], check=True, timeout=30, cwd=ROOT)


class NegativeDemoConsumer(unittest.TestCase):
    def test_actual_options_parser(self):
        demo = (ROOT / "mGFX/demo/post_negative/main.cpp").read_text()
        start = demo.index("namespace {\nenum class Mode")
        end_marker = "} // namespace"
        end = demo.index(end_marker, start) + len(end_marker)
        parser = demo[start:end]
        fixture = r'''
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string_view>
// OPTIONS_PARSER
int main(int argc, char** argv) {
    try {
        const auto options = parseOptions(argc, argv);
        std::printf("%d %.9g %d %d %u %.17g\n", int(options.mode),
                    double(options.strength), options.visible, options.composedFxaa,
                    options.frames, options.seconds);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
'''
        WORK.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=WORK) as directory:
            source = Path(directory) / "options.cpp"
            binary = Path(directory) / "options"
            source.write_text(fixture.replace("// OPTIONS_PARSER", parser))
            cxx = shlex.split(os.environ.get("CXX", "c++"))
            self.assertTrue(cxx, "CXX is empty")
            subprocess.run(cxx + ["-std=c++23", "-Wall", "-Wextra", "-pedantic",
                                  str(source), "-o", str(binary)], check=True, timeout=120, cwd=ROOT)

            def run(*arguments):
                return subprocess.run([str(binary), *arguments], capture_output=True,
                                      text=True, timeout=10, cwd=ROOT)

            valid = [
                ((), "1 1 0 0 120 30"),
                (("--mode", "off"), "0 1 0 0 120 30"),
                (("--mode", "linear"), "1 1 0 0 120 30"),
                (("--mode", "display", "--strength", "0", "--frames", "1",
                  "--seconds", "3600", "--visible", "--composed-fxaa"), "2 0 1 1 1 3600"),
                (("--strength", "1", "--frames", "4294967295", "--seconds", "0.5",
                  "--visible", "--hidden"), "1 1 0 0 4294967295 0.5"),
            ]
            for arguments, expected in valid:
                with self.subTest(arguments=arguments):
                    result = run(*arguments)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(result.stdout.strip(), expected)

            invalid = [
                ("--unknown",), ("--mode", "invalid"), ("--mode",),
                ("--strength",), ("--frames",), ("--seconds",),
                ("--strength", "-0.01"), ("--strength", "1.01"),
                ("--strength", "nan"), ("--strength", "inf"), ("--strength", "0.5x"),
                ("--strength", ""), ("--frames", "0"), ("--frames", "-1"),
                ("--frames", "4294967296"), ("--frames", "1x"),
                ("--seconds", "0"), ("--seconds", "-1"), ("--seconds", "3600.1"),
                ("--seconds", "nan"), ("--seconds", "inf"), ("--seconds", "1s"),
            ]
            for arguments in invalid:
                with self.subTest(arguments=arguments):
                    result = run(*arguments)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    self.assertTrue(result.stderr.strip())

    def test_actual_sample_syntax(self):
        if not (GLM / "glm/glm.hpp").is_file():
            self.skipTest(f"GLM headers unavailable at {GLM}; set MGFX_TEST_GLM_INCLUDE")
        cxx = shlex.split(os.environ.get("CXX", "c++"))
        self.assertTrue(cxx, "CXX is empty")
        subprocess.run(cxx + ["-std=c++23", "-fsyntax-only", "-DMGFX_ENABLE_COLOR_INVERT_POST=1",
                              "-DGLM_FORCE_DEPTH_ZERO_TO_ONE", "-DGLM_FORCE_RADIANS",
                              "-I", str(ROOT / "mGFX/include"), "-I", str(GLM),
                              str(ROOT / "mGFX/demo/post_negative/main.cpp")],
                       check=True, timeout=120, cwd=ROOT)


if __name__ == "__main__":
    unittest.main()
