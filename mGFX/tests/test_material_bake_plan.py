"""Test the production bake plan and recording without a Vulkan device."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'mGFX/src/nature/ProceduralMaterialBake.cpp'
HEADER = ROOT / 'mGFX/src/nature/ProceduralMaterialBakePlan.h'


def extract(text, signature, terminator='}'):
    start = text.index(signature)
    opening = text.index('{', start)
    depth = 0
    for pos in range(opening, len(text)):
        if text[pos] == '{':
            depth += 1
        elif text[pos] == '}':
            depth -= 1
            if not depth:
                return text[start:pos + 1] + (';' if terminator == ';' else '')
    raise AssertionError('unbalanced production definition: ' + signature)


def run(command, label, env, expected=None, exact_failure=False):
    result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True,
                            text=True, timeout=60)
    output = result.stdout + result.stderr
    if expected:
        missed = (result.returncode != 1 or result.stdout != '' or result.stderr != expected + '\n'
                  if exact_failure else result.returncode == 0 or expected not in output)
        if missed:
            raise AssertionError(f'{label} missed the intended defect:\n{output}')
        print(f'{label}: expected failure observed', flush=True)
    elif result.returncode:
        raise AssertionError(f'{label} failed ({result.returncode}):\n{output}')
    else:
        print(f'{label}: passed', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', default=os.environ.get('CXX', 'c++'))
    parser.add_argument('--controls', action='store_true')
    parser.add_argument('--admission-controls', action='store_true')
    parser.add_argument('--syntax', action='store_true')
    args = parser.parse_args()
    compiler = shlex.split(args.compiler)
    flags = ['-std=c++23', '-O0', '-g0', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
             '-Wno-missing-field-initializers', '-fsanitize=undefined',
             '-fno-sanitize-recover=undefined']
    output = ROOT / 'build-slice-checks/material-bake-plan'
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='plan-', dir=output) as temporary:
        work = Path(temporary)
        env = dict(os.environ, TMPDIR=str(work))
        includes = ['-I' + str(work), '-I' + str(ROOT / 'mGFX/include')]
        source = SOURCE.read_text()
        (work / 'bake_push.inc').write_text(extract(source, 'struct BakePush', ';') + '\n')
        (work / 'record_bake.inc').write_text(
            extract(source, 'bool isFoliage(') + '\n' + extract(source, 'void recordBake(') + '\n')
        recipe = work / 'recipe.o'
        run(compiler + flags + includes + ['-c', str(ROOT / 'mGFX/src/nature/ProceduralMaterial.cpp'),
                                         '-o', str(recipe)], 'compile recipe', env)
        header = HEADER.read_text()

        def execute(name, content, expected=None, exact_failure=False):
            (work / 'ProceduralMaterialBakePlan.h').write_text(content)
            binary = work / name
            run(compiler + flags + includes + [str(ROOT / 'mGFX/tests/test_material_bake_plan.cpp'),
                                               str(recipe), '-o', str(binary)], 'compile ' + name, env)
            run([str(binary)], name, env, expected, exact_failure)

        execute('production', header)
        if args.controls:
            for name, old, new, expected in (
                ('bad-channel-offset', 'std::uint64_t(channel) * plan.chainPixels',
                 'std::uint64_t(channel + 1) * plan.chainPixels', 'copy offset'),
                ('bad-mip', '{VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1}',
                 '{VK_IMAGE_ASPECT_COLOR_BIT, mip + 1, 0, 1}', 'mip subresource'),
            ):
                if header.count(old) != 1:
                    raise AssertionError('control boundary changed: ' + name)
                execute(name, header.replace(old, new, 1), expected)
        if args.admission_controls:
            admission = 'outputCount > (maxPayloadBytes - footprint.scratchBytes) / footprint.outputBytes'
            for name, replacement, expected in (
                ('ignored-output-count',
                 '(outputCount > 0 && 1 > (maxPayloadBytes - footprint.scratchBytes) / footprint.outputBytes)',
                 'aggregate one byte short budget accepted'),
                ('overflowing-output-count',
                 'outputCount * footprint.outputBytes > (maxPayloadBytes - footprint.scratchBytes)',
                 'overflowing aggregate count accepted'),
            ):
                if header.count(admission) != 1:
                    raise AssertionError('control boundary changed: ' + name)
                execute(name, header.replace(admission, replacement, 1), expected, exact_failure=True)
        if args.syntax:
            paths = [Path(p) for p in os.environ.get('MGFX_TEST_GLM_INCLUDE', '').split(';') if p]
            if not paths:
                paths = [ROOT / 'build/mgfx-core-system/_deps/glm-src']
            if not any((path / 'glm/glm.hpp').is_file() for path in paths):
                raise SystemExit('GLM headers unavailable; set MGFX_TEST_GLM_INCLUDE')
            glm = [item for path in paths for item in ('-isystem', str(path))]
            run(compiler + flags + ['-DGLM_ENABLE_EXPERIMENTAL'] + glm +
                ['-I' + str(ROOT / 'mGFX/include'), '-fsyntax-only', str(SOURCE)],
                'syntax baker translation unit', env)


if __name__ == '__main__':
    main()
