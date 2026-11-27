"""Qualify actual MaterialLibrary.cpp with device-free native sink definitions."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess

from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'mGFX/src/MaterialLibrary.cpp'


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise AssertionError('mutation boundary is not unique: ' + repr(old))
    return source.replace(old, new, 1)


def mutations(source):
    yield ('context', source.replace('!context || !image.belongsTo(*context)',
                                     'context == nullptr', 1), 'invalid pointer image admitted')
    yield ('sampled-usage', source.replace('!image.hasSampledUsage()',
                                          'false && !image.hasSampledUsage()', 1), 'invalid pointer image admitted')
    yield ('2d-shape', source.replace('image.depth() != 1U', 'image.depth() == 0U', 1),
           'invalid pointer image admitted')
    create = block(source, 'MaterialHandle MaterialLibrary::createMaterialImpl(')
    validation = '    validateMaterialTextureImages(key, m_ctx);\n'
    changed = create.replace(validation, '', 1).replace('    collectCompleted(m_completedSubmission);',
                validation + '    collectCompleted(m_completedSubmission);', 1)
    yield ('late-cache-validation', source.replace(create, changed, 1), 'invalid cache-key image admitted')
    replace = block(source, 'void MaterialLibrary::updateMaterialTextures(')
    changed = replace_once(replace, validation, '')
    changed = replace_once(changed, '    ++e.revision;\n', '    ++e.revision;\n' + validation)
    yield ('late-pointer-validation', source.replace(replace, changed, 1),
           'pointer rejection changed desired/frozen state')
    edit = block(source, 'void MaterialLibrary::updateMaterialImageBindings(')
    validation_region = edit.split('    auto& e = m_materials[h];', 1)[0]
    validation_loop = block(validation_region, '    for (const auto& binding : bindings)')
    changed = edit.replace(validation_loop, '', 1)
    changed = changed.rsplit('}', 1)[0] + validation_loop + '\n}'
    yield ('late-whole-edit-validation', source.replace(edit, changed, 1),
           'mixed edit changed desired/frozen state')
    yield ('missing-owned-image-validation', source.replace(
        '            validateMaterialImage(*binding.owner, m_ctx);', '', 1), 'invalid owned image admitted')
    publish = block(source, 'void MaterialLibrary::publishFrame(')
    changed = replace_once(publish, '    frame.publishedScalars = e.key.ubo;\n', '')
    yield ('missing-published-scalars', source.replace(publish, changed, 1),
           'published scalar mirror differs from uploaded payload')
    get = block(source, 'const MaterialEntry& MaterialLibrary::get(MaterialHandle handle)')
    changed = replace_once(get, '    if (m_frameActive && !e.frozen) {', '    if (m_frameActive) {')
    yield ('premature-frozen-publication', source.replace(get, changed, 1),
           'frozen material publication changed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=ROOT / 'build-slice-checks/material-image-admission')
    parser.add_argument('--negative-controls', action='store_true')
    parser.add_argument('--control', action='append', default=[], metavar='NAME',
                        help='run a named negative control (repeatable)')
    options = parser.parse_args()
    output = options.output.resolve()
    output.relative_to(ROOT)
    output.mkdir(parents=True, exist_ok=True)
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    flags = ['-std=c++23', '-O0', '-UNDEBUG', '-DGLM_ENABLE_EXPERIMENTAL',
             '-Wall', '-Wextra', '-Werror', '-Wno-class-memaccess',
             '-fsanitize=undefined', '-fno-sanitize-recover=undefined',
             '-I' + str(ROOT / 'mGFX/tests/buffer_fixture'), '-I' + str(ROOT / 'mGFX/include'),
             '-I' + str(ROOT / 'mGFX/src')]
    glm = os.environ.get('MGFX_TEST_GLM_INCLUDE', str(ROOT / 'build/mgfx-launcher/_deps/glm-src'))
    flags += ['-I' + path for path in glm.split(';') if path]
    flags += ['-I' + path for path in os.environ.get('MGFX_TEST_VULKAN_INCLUDE', '').split(';') if path]

    def compile_object(source, name):
        obj = output / (name + '.o')
        result = subprocess.run(compiler + flags + ['-c', str(source), '-o', str(obj)],
                                cwd=ROOT, capture_output=True, text=True, timeout=45)
        if result.returncode:
            raise AssertionError('isolated compile failed:\n' + result.stdout + result.stderr)
        return obj

    pack = compile_object(ROOT / 'mGFX/src/pbr/MaterialPack.cpp', 'pack')
    fixture = compile_object(ROOT / 'mGFX/tests/test_material_image_admission.cpp', 'fixture')

    def run(library, name, expected=None):
        binary = output / ('control' if expected else 'contract')
        linked = subprocess.run(compiler + ['-fsanitize=undefined', '-fno-sanitize-recover=undefined',
            str(library), str(pack), str(fixture), '-o', str(binary)],
            cwd=ROOT, capture_output=True, text=True, timeout=15)
        if linked.returncode:
            raise AssertionError('isolated link failed:\n' + linked.stdout + linked.stderr)
        result = subprocess.run([str(binary)], cwd=ROOT, capture_output=True, text=True, timeout=10)
        if expected:
            if result.returncode == 0 or expected not in result.stderr:
                raise AssertionError(name + ' escaped targeted control:\n' + result.stdout + result.stderr)
            print(name + ': expected assertion rejected defect', flush=True)
        elif result.returncode:
            raise AssertionError(result.stdout + result.stderr)
        else:
            print(result.stdout.strip(), flush=True)

    run(compile_object(SOURCE, 'library'), 'production')
    if options.negative_controls or options.control:
        source = SOURCE.read_text()
        generated = output / 'mutated.cpp'
        selected = set(options.control)
        found = set()
        try:
            for name, changed, expected in mutations(source):
                if selected and not options.negative_controls and name not in selected:
                    continue
                found.add(name)
                if changed == source:
                    raise AssertionError('mutation boundary changed: ' + name)
                generated.write_text(changed)
                run(compile_object(generated, 'mutated'), name, expected)
            if selected - found:
                raise AssertionError('unknown negative controls: ' + ', '.join(sorted(selected - found)))
        finally:
            generated.write_text(source)


if __name__ == '__main__':
    main()
