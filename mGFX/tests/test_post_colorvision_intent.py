#!/usr/bin/env python3
"""Check family-local preview intent and the actual sample sequence without a GPU."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / 'build-slice-checks/post-colorvision-intent'
GLM = ROOT / 'build/mgfx-core-system/_deps/glm-src'

DEMO_CHECK = r'''
#include "mgfx/RenderQuality.h"
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// DEMO_OPTIONS

void require(bool value) {
    if (!value) throw std::runtime_error("color-vision sample options/sequence check failed");
}
Options parse(std::initializer_list<const char*> args) {
    std::vector<std::string> strings{"sample"};
    for (const char* arg : args) strings.emplace_back(arg);
    std::vector<char*> argv;
    for (auto& value : strings) argv.push_back(value.data());
    return parseOptions(static_cast<int>(argv.size()), argv.data());
}
int main() {
    auto options = parse({});
    require(options.mode == 1 && options.cycleEvery == 0 && options.frames == 120);
    require(previewMode(options, 0) == 1 && previewMode(options, 100) == 1);
    options = parse({"--mode", "off", "--cycle-every", "2", "--implementation", "display",
                     "--strength", "0.5", "--frames", "8", "--seconds", "5", "--visible",
                     "--composed-fxaa"});
    require(options.mode == 0 && options.cycleEvery == 2 && options.frames == 8);
    require(options.implementation == mgfx::ColorVisionImplementation::DisplayRgbMatrix);
    require(options.strength == 0.5f && options.seconds == 5 && options.visible && options.composedFxaa);
    const int expected[] = {0,0,1,1,2,2,3,3,0,0};
    for (std::uint32_t submitted = 0; submitted < 10; ++submitted) {
        require(previewMode(options, submitted) == expected[submitted]);
        require(previewMode(options, submitted) == expected[submitted]); // retry does not advance
    }
    options = parse({"--mode", "tritanopia", "--cycle-every", "1", "--hidden"});
    require(!options.visible);
    require(previewMode(options, 0) == 3 && previewMode(options, 1) == 0);
    require(previewMode(options, 2) == 1 && previewMode(options, 3) == 2);
    require(previewMode(options, std::numeric_limits<std::uint32_t>::max()) == 2);
    options = parse({"--mode", "deuteranopia", "--cycle-every", "4294967295"});
    require(previewMode(options, 0) == 2);
    require(previewMode(options, std::numeric_limits<std::uint32_t>::max()) == 3);
    for (const char* bad : {"0", "-1", "4294967296", "1junk", "nan", ""}) {
        bool rejected = false;
        try { (void)parse({"--cycle-every", bad}); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected);
    }
    bool rejected = false;
    try { (void)parse({"--cycle-every"}); }
    catch (const std::invalid_argument&) { rejected = true; }
    require(rejected);
}
'''


def run(command):
    result = subprocess.run([str(part) for part in command], cwd=ROOT,
                            capture_output=True, text=True, timeout=60)
    if result.returncode:
        raise RuntimeError(f'{shlex.join(map(str, command))}\n{result.stdout}{result.stderr}')


def main():
    demo = (ROOT / 'mGFX/demo/post_colorvision/main.cpp').read_text()
    begin, end = 'namespace {\n', '\n} // namespace'
    if demo.count(begin) != 1 or demo.count(end) != 1:
        raise RuntimeError('sample options/sequence boundary changed')
    helpers = demo.split(begin, 1)[1].split(end, 1)[0]
    pipeline = (ROOT / 'mGFX/src/PostProcessPipeline.cpp').read_text()
    WORK.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='run-', dir=WORK) as directory:
        output = Path(directory)
        sample = output / 'sample.cpp'
        sample.write_text(DEMO_CHECK.replace('// DEMO_OPTIONS', helpers))
        (output / 'post_time_composition.inc').write_text(
            block(pipeline, 'void PostProcessPipeline::prepareCompositionFamily(') + '\n')
        compiler = shlex.split(os.environ.get('CXX', 'c++'))
        if not compiler:
            raise RuntimeError('CXX is empty')
        common = compiler + ['-std=c++23', '-O0', '-g0', '-UNDEBUG', '-Wall', '-Wextra',
                             '-Werror', '-pedantic', '-fsanitize=undefined',
                             '-fno-sanitize-recover=undefined', '-DMGFX_ENABLE_COLOR_VISION_POST=1',
                             '-I', str(ROOT / 'mGFX/include'), '-isystem', str(GLM), '-I', str(output)]
        for name, source in (
                ('intent', ROOT / 'mGFX/tests/test_post_colorvision_intent.cpp'),
                ('sample-sequence', sample),
                ('composition-family', ROOT / 'mGFX/tests/test_post_time_demand.cpp')):
            binary = output / name
            run(common + [source, '-o', binary])
            run([binary])
            print(f'PASS {name} (UBSan)', flush=True)

        # Syntax only: do not configure, link or execute the renderer.
        run(common + ['-fsyntax-only', ROOT / 'mGFX/demo/post_colorvision/main.cpp'])
        print('PASS sample C++23 syntax', flush=True)


if __name__ == '__main__':
    main()
