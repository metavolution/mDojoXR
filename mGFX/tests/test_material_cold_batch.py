"""Exercise the extracted production cold batch and native command owner without a device."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'mGFX/src/nature/ProceduralMaterialBake.cpp'


def extract(text, signature):
    start = text.index(signature)
    opening = text.index('{', start)
    depth = 0
    for pos in range(opening, len(text)):
        if text[pos] == '{':
            depth += 1
        elif text[pos] == '}':
            depth -= 1
            if not depth:
                return text[start:pos + 1]
    raise AssertionError('unbalanced production definition: ' + signature)


def run(command, label, env, expected=None):
    result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, text=True, timeout=60)
    if expected is not None:
        if result.returncode != 1 or result.stdout or result.stderr != expected + '\n':
            raise AssertionError(f'{label} missed exact failure ({result.returncode}):\n{result.stdout}{result.stderr}')
        print(f'{label}: expected failure observed', flush=True)
    elif result.returncode:
        raise AssertionError(f'{label} failed ({result.returncode}):\n{result.stdout}{result.stderr}')
    else:
        print(f'{label}: passed', flush=True)


def replace_once(text, old, new, name):
    if text.count(old) != 1:
        raise AssertionError('control boundary changed: ' + name)
    return text.replace(old, new, 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', default=os.environ.get('CXX', 'c++'))
    parser.add_argument('--controls', action='store_true')
    args = parser.parse_args()
    compiler = shlex.split(args.compiler)
    flags = ['-std=c++23', '-O0', '-g0', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
             '-Wno-missing-field-initializers', '-fsanitize=undefined', '-fno-sanitize-recover=undefined']
    output = ROOT / 'build-slice-checks/material-cold-batch'
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='cold-batch-', dir=output) as temporary:
        work = Path(temporary)
        env = dict(os.environ, TMPDIR=str(work))
        includes = ['-I' + str(work), '-I' + str(ROOT / 'mGFX/tests/buffer_fixture'),
                    '-I' + str(ROOT / 'mGFX/src/nature'), '-I' + str(ROOT / 'mGFX/src/vk'),
                    '-I' + str(ROOT / 'mGFX/include')]
        recipe = work / 'recipe.o'
        run(compiler + flags + includes + ['-c', str(ROOT / 'mGFX/src/nature/ProceduralMaterial.cpp'),
                                         '-o', str(recipe)], 'compile recipe', env)
        batch = extract(SOURCE.read_text(), 'std::vector<std::shared_ptr<const SurfaceMaterialImages>> bakeMaterials(')

        def execute(name, content, expected=None):
            (work / 'bake_materials.inc').write_text(content + '\n')
            binary = work / name
            run(compiler + flags + includes + [str(ROOT / 'mGFX/tests/test_material_cold_batch.cpp'),
                                               str(recipe), '-o', str(binary)], 'compile ' + name, env)
            run([str(binary)], name, env, expected)

        execute('production', batch)
        if args.controls:
            mutations = [
                ('dropped-count', 'validateBakeDevice(ctx, extent, maxPayloadBytes, recipes.size())',
                 'validateBakeDevice(ctx, extent, maxPayloadBytes)', 'aggregate budget admission allocated resources'),
                ('missing-barrier', 'vkCmdPipelineBarrier2(cmd, &dependency);', '(void)dependency;', 'scratch barrier count'),
                ('wrong-barrier', 'barrier.size = plan.scratchBytes;', 'barrier.size = plan.scratchBytes - 1;', 'scratch barrier arguments'),
                ('repeated-submit', 'commands.submitAndWait();', 'commands.submitAndWait(); commands.submitAndWait();', 'successful batch threw'),
                ('skipped-prevalidation', 'for (const auto& recipe : recipes) requested.push_back(materialGeneratePush(recipe, extent));',
                 'for (const auto& recipe : recipes) requested.push_back(MaterialGeneratePush{extent, recipe.seed, static_cast<std::uint32_t>(recipe.family), recipe.tileMeters, recipe.grainMeters, recipe.hue});', 'later recipe not prevalidated'),
            ]
            for name, old, new, expected in mutations:
                execute(name, replace_once(batch, old, new, name), expected)
            # Force an unexpected submission failure with the actual command owner
            # declared before the resources. The wait endpoint checks weak tokens
            # and stops before any native handle could be dereferenced.
            premature = replace_once(batch,
                '    std::vector<std::shared_ptr<const SurfaceMaterialImages>> results;',
                '    mgfx::vk::ColdGraphicsCommands commands(ctx.device());\n    std::vector<std::shared_ptr<const SurfaceMaterialImages>> results;', 'premature owner')
            premature = replace_once(premature,
                '    mgfx::vk::ColdGraphicsCommands commands(ctx.device());\n    const VkCommandBuffer cmd = commands.commandBuffer();',
                '    const VkCommandBuffer cmd = commands.commandBuffer();', 'old owner')
            premature = replace_once(premature, '    commands.submitAndWait();',
                                      '    state.submitResult = VK_ERROR_UNKNOWN;\n    commands.submitAndWait();', 'unexpected submit')
            execute('premature-owner', premature, 'resources released during wait')


if __name__ == '__main__':
    main()
