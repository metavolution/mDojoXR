"""Run the geometry editor's extracted caller policy with host endpoints."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'mGFX/examples/nature_geometry/native.cpp'
FIXTURE = ROOT / 'mGFX/tests/test_nature_geometry_material_editor.cpp'
RECIPE = ROOT / 'mGFX/src/nature/ProceduralMaterial.cpp'


def between(text, first, last, include_last=False):
    if text.count(first) != 1 or text.count(last) != 1:
        raise AssertionError(f'extraction boundary changed: {first!r} / {last!r}')
    start = text.index(first)
    end = text.index(last, start) + (len(last) if include_last else 0)
    return text[start:end]


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise AssertionError(f'mutation boundary changed: {old!r}')
    return text.replace(old, new, 1)


def run(command, label, expected=None):
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=90)
    if expected is not None:
        if result.returncode != 1 or result.stdout or result.stderr.strip() != expected:
            raise AssertionError(f'{label}: expected runtime assertion {expected!r}, got {result.returncode}\n{result.stdout}\n{result.stderr}')
        print(f'{label}: expected assertion observed')
    elif result.returncode:
        raise AssertionError(f'{label}: failed ({result.returncode})\n{result.stdout}\n{result.stderr}')
    else:
        print(f'{label}: passed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', default=os.environ.get('CXX', 'c++'))
    parser.add_argument('--control', action='append', default=[], choices=['replay', 'revision-match', 'recipe-match', 'publication', 'cooldown', 'capture-guard', 'capture-desired', 'capture-harvest', 'capture-exception'])
    args = parser.parse_args()
    source = SOURCE.read_text()
    declarations = between(source, 'struct MaterialValues {', 'bool writeMaterialIdentity(')
    writer = between(source, 'bool writeMaterialIdentity(', 'template<class T> bool number(')
    reload_gate = between(source, '        const bool reloadKey =', '        const bool timedEdit=')
    reload_gate = reload_gate.replace('std::chrono::steady_clock::now()', 'FakeClock::now()')
    capture = between(source, '        const bool space =', '        const float cameraDistance=')
    lambdas = between(source, '    const auto publishMaterial=[&]', '    while (!ctx.shouldClose()) {')
    frame = between(source, '        const bool timedEdit=', '        yaw += dt *')
    # The clock substitution preserves the source duration/deadline expression; only
    # now() is controlled so submit failure can consume a known amount of time.
    frame = replace_once(frame, 'std::chrono::steady_clock::now()-start', 'FakeClock::now()-start')
    tail = between(source, '    if (timedMaterialPending) std::cerr << "timed material edit was not published before exit', '    return 0;\n} catch (const std::exception& e) {', True).rsplit('\n} catch', 1)[0]
    mutations = {
        'capture-guard': ('if (!capturePending && ((space && !spaceWasDown) || automatic))', 'if (((space && !spaceWasDown) || automatic))', 'capture overlap reached endpoint'),
        'capture-desired': ('const auto materialValues=activeMaterial->values;', 'const auto materialValues=desiredMaterial;', 'capture sidecar did not preserve selected wetness'),
        'capture-exception': ('captureFailed = true;\n                    throw;', 'throw;', 'failed capture did not release freeze and fail exit'),
        'capture-harvest': ('if (materialBaker && !capturePending) {', 'if (materialBaker) {', 'capture harvested or published while pending'),
        'replay': ('materialBaker->request(edited.recipe)', 'materialBaker->requestIfChanged(edited.recipe)', 'replay did not force a fresh request'),
        'revision-match': ('generation->revision==desiredBakeRevision && ', '', 'mismatched revision selected'),
        'recipe-match': ('generation->recipe==desiredMaterial.recipe &&\n            ', '', 'mismatched recipe selected'),
        'publication': (
            '        auto next=prepareMaterial(engine,values,activeMaterial->revision+1,std::move(images));\n        if (temporalInstances) advanceTemporalRevision();',
            '        if (temporalInstances) advanceTemporalRevision();\n        auto next=prepareMaterial(engine,values,activeMaterial->revision+1,std::move(images));',
            'binding failure advanced selection'),
        'cooldown': ('elapsed>=nextBakeAttemptTime', 'true', 'cooldown allowed an early retry'),
    }
    output = ROOT / 'build-slice-checks/nature-geometry-material-editor'
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='fixture-', dir=output) as tmp:
        work = Path(tmp)
        os.environ['TMPDIR'] = str(work)
        flags = ['-std=c++23', '-O0', '-g0', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-pedantic', '-fsanitize=undefined', '-fno-sanitize-recover=undefined', '-I' + str(ROOT / 'mGFX/include'), '-I' + str(work)]
        compiler = shlex.split(args.compiler)
        (work / 'declarations.inc').write_text(declarations)
        (work / 'writer.inc').write_text(writer)
        (work / 'reload.inc').write_text(reload_gate)
        (work / 'tail.inc').write_text(tail)
        run(compiler + flags + ['-c', str(RECIPE), '-o', str(work / 'recipe.o')], 'compile recipe')
        for name in ['production'] + args.control:
            selected_frame, selected_lambdas, selected_capture = frame, lambdas, capture
            if name != 'production':
                old, new, _ = mutations[name]
                if name in ('capture-guard', 'capture-desired', 'capture-exception'):
                    selected_capture = replace_once(capture, old, new)
                elif name in ('publication', 'revision-match', 'recipe-match'):
                    selected_lambdas = replace_once(lambdas, old, new)
                else:
                    selected_frame = replace_once(frame, old, new)
            (work / 'lambdas.inc').write_text(selected_lambdas)
            (work / 'frame.inc').write_text(selected_frame)
            (work / 'capture.inc').write_text(selected_capture)
            obj, binary = work / (name + '.o'), work / name
            run(compiler + flags + ['-c', str(FIXTURE), '-o', str(obj)], 'compile ' + name)
            run(compiler + flags + [str(obj), str(work / 'recipe.o'), '-o', str(binary)], 'link ' + name)
            run([str(binary)], name, mutations[name][2] if name != 'production' else None)


if __name__ == '__main__':
    main()
