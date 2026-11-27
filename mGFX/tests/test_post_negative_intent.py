#!/usr/bin/env python3
"""Exercise real negative intent, packer, and sample helpers without a GPU."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / 'build-slice-checks/post-negative-intent'
GLM = Path(os.environ.get('MGFX_TEST_GLM_INCLUDE', ROOT / 'build/mgfx-core-system/_deps/glm-src'))

DEMO_CHECK = r'''
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
// DEMO_OPTIONS
void require(bool value, const char* name) {
    if (!value) throw std::runtime_error(name);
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
    require(options.mode == Mode::Linear && options.fadeFrames == 0 && options.frames == 120,
            "default options");
    require(previewStrength(options, 0) == 1 && previewStrength(options, 100) == 1, "default static");
    options = parse({"--mode", "display", "--strength", "0.8"});
    require(previewStrength(options, 0) == 0.8f && previewStrength(options, 100) == 0.8f, "static strength");
    options = parse({"--mode", "off", "--strength", "0.8", "--fade-frames", "2"});
    for (std::uint32_t i = 0; i < 8; ++i)
        require(previewStrength(options, i) == 0, "off stays zero");
    options = parse({"--strength", "0.8", "--fade-frames", "1"});
    const float one[] = {0, 0.8f, 0, 0.8f, 0};
    for (std::uint32_t i = 0; i < 5; ++i) {
        require(previewStrength(options, i) == one[i], "one-frame triangle");
        require(previewStrength(options, i) == one[i], "retry keeps sequence");
    }
    options = parse({"--strength", "0.8", "--fade-frames", "2"});
    const float two[] = {0, 0.4f, 0.8f, 0.4f, 0, 0.4f};
    for (std::uint32_t i = 0; i < 6; ++i) {
        require(previewStrength(options, i) == two[i], "two-frame triangle");
        require(previewStrength(options, i) == two[i], "retry keeps sequence");
    }
    options = parse({"--fade-frames", "4294967295"});
    require(options.fadeFrames == std::numeric_limits<std::uint32_t>::max(), "maximum parsed");
    require(previewStrength(options, 0) == 0 &&
            previewStrength(options, std::numeric_limits<std::uint32_t>::max()) == 1,
            "maximum period arithmetic");
    for (const char* bad : {"0", "-1", "4294967296", "1x", "nan", ""}) {
        bool rejected = false;
        try { (void)parse({"--fade-frames", bad}); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "invalid fade rejected");
    }
    bool rejected = false;
    try { (void)parse({"--fade-frames"}); }
    catch (const std::invalid_argument&) { rejected = true; }
    require(rejected, "missing fade rejected");
}
'''


def run(command, *, expected_failure=None):
    result = subprocess.run([str(part) for part in command], cwd=ROOT,
                            capture_output=True, text=True, timeout=60)
    if expected_failure is None:
        if result.returncode:
            raise RuntimeError(f'{shlex.join(map(str, command))}\n{result.stdout}{result.stderr}')
    elif not result.returncode or expected_failure not in result.stderr:
        raise RuntimeError(f'mutation did not fail at {expected_failure!r}:\n'
                           f'{shlex.join(map(str, command))}\n{result.stdout}{result.stderr}')


def main():
    if not (GLM / 'glm/glm.hpp').is_file():
        raise RuntimeError(f'GLM headers unavailable at {GLM}; set MGFX_TEST_GLM_INCLUDE')
    demo = (ROOT / 'mGFX/demo/post_negative/main.cpp').read_text()
    begin, end = 'namespace {\n', '\n} // namespace'
    if demo.count(begin) != 1 or demo.count(end) != 1:
        raise RuntimeError('sample options/sequence boundary changed')
    helpers = demo.split(begin, 1)[1].split(end, 1)[0]
    engine = (ROOT / 'mGFX/src/Engine.cpp').read_text()
    family = engine.split('vk::FrameOutcome Engine::runFrameFamily(', 1)[1]
    resolve = family.index('const auto framePost = postIntent.resolve(m_runtimePostProcess);')
    install = family.index('m_postPipeline->setRuntimeSettings(framePost);', resolve)
    callback = family.index('cb(drawable);', install)
    if not resolve < install < callback:
        raise RuntimeError('frame post snapshot must be installed before collection callback')
    WORK.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='run-', dir=WORK) as directory:
        output = Path(directory)
        sample = output / 'sample.cpp'
        sample.write_text(DEMO_CHECK.replace('// DEMO_OPTIONS', helpers))
        compiler = shlex.split(os.environ.get('CXX', 'c++'))
        if not compiler:
            raise RuntimeError('CXX is empty')
        common = compiler + ['-std=c++23', '-O0', '-g0', '-UNDEBUG', '-Wall', '-Wextra',
                             '-Werror', '-pedantic', '-fsanitize=undefined',
                             '-fno-sanitize-recover=undefined', '-DMGFX_ENABLE_COLOR_INVERT_POST=1',
                             '-I', str(ROOT / 'mGFX/include'), '-isystem', str(GLM)]
        fixture = ROOT / 'mGFX/tests/test_post_negative_intent.cpp'
        for name, source in (('intent', fixture), ('sample-sequence', sample)):
            binary = output / name
            run(common + [source, '-o', binary])
            run([binary])
            print(f'PASS {name} (UBSan)', flush=True)
        header = (ROOT / 'mGFX/include/mgfx/PostProcessFrameIntent.h').read_text()
        mutations = (
            ('ignore-override', 'colorInvertStrength.value_or(baseline.colorInvertStrength)',
             'baseline.colorInvertStrength', 'positive', 'positive override'),
            ('zero-as-inherit', 'colorInvertStrength.value_or(baseline.colorInvertStrength)',
             '(colorInvertStrength && *colorInvertStrength != 0.0f ? *colorInvertStrength : baseline.colorInvertStrength)',
             'zero', 'explicit zero override'),
            ('no-finite-guard', '&& finite(colorInvertStrength)', '&& true',
             'finite', 'nonfinite override rejected'),
        )
        for name, old, new, argument, failure in mutations:
            if header.count(old) != 1:
                raise RuntimeError(f'{name} mutation anchor changed')
            overlay = output / name
            (overlay / 'mgfx').mkdir(parents=True)
            (overlay / 'mgfx/PostProcessFrameIntent.h').write_text(header.replace(old, new))
            binary = output / (name + '-binary')
            run(compiler + ['-I', str(overlay)] + common[len(compiler):] + [fixture, '-o', binary])
            run([binary, argument], expected_failure=failure)
            print(f'PASS mutation {name}: {failure}', flush=True)
        run(common + ['-fsyntax-only', ROOT / 'mGFX/demo/post_negative/main.cpp'])
        print('PASS sample C++23 syntax and Engine snapshot ordering', flush=True)


if __name__ == '__main__':
    main()
