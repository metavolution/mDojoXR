"""Execute current owner construction statements and real pass/reload/recording code.

Only bounded constructor fragments are extracted: this is not a complete Engine
or Vulkan qualification. The MeshPass/PlanarReflectionPass translation units are
compiled unchanged, with the existing device/pipeline doubles.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCENE = ROOT / 'mGFX/src'


def block(source, marker):
    if source.count(marker) != 1:
        raise AssertionError(f'production boundary is not unique: {marker!r}')
    start = source.index(marker)
    brace = source.index('{', start + len(marker) - 1)
    tokens = re.finditer(r'''//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|[{}]''',
                         source[brace:], re.DOTALL)
    depth = 0
    for token in tokens:
        if token.group() == '{':
            depth += 1
        elif token.group() == '}':
            depth -= 1
            if depth == 0:
                return source[start:brace + token.end()]
    raise AssertionError(f'unclosed production boundary: {marker!r}')


def owner_source():
    engine = (SCENE / 'Engine.cpp').read_text()
    orchestrator = (SCENE / 'FrameOrchestrator.cpp').read_text()
    signature = 'void Engine::ensurePlanarReflectionPass('
    if engine.count(signature) != 1 or engine.count('std::make_unique<PlanarReflectionPass>(') != 1:
        raise AssertionError('reflection construction must have one Engine-owned boundary')
    if 'std::make_unique<PlanarReflectionPass>(' in orchestrator:
        raise AssertionError('orchestrator regained reflection construction policy')
    helper = block(engine, signature).replace('Engine::', 'RecordingPolicyOwnerFixture::', 1)
    # The constructor has braced member initializers, so start at its body.
    constructor = block(engine, 'cfg.meshRecipes.enabled && cfg.meshRecipes.terrainLayers) {')
    prepare = block(engine, 'void Engine::preparePlanarReflectionView(')
    guard_start = 'if (cfg.indirectDrawRecording.maxCallsPerBatch == 0U)'
    if constructor.count(guard_start) != 1:
        raise AssertionError('Engine recording policy admission changed')
    guard_pos = constructor.index(guard_start)
    guard = constructor[guard_pos:constructor.index(';', guard_pos) + 1]
    if 'throw std::invalid_argument(' not in guard:
        raise AssertionError('Engine recording policy admission no longer throws')
    begin = 'const auto pipelinePlan = resolvePresentationPipelinePlan('
    finish = 'm_meshPass = std::make_unique<MeshPass>(m_ctx, mpCfg);'
    if constructor.count(begin) != 1 or constructor.count(finish) != 1:
        raise AssertionError('main construction boundary changed: reconcile actual-source fixture')
    main = constructor[constructor.index(begin):constructor.index(finish) + len(finish)]
    call = 'ensurePlanarReflectionPass(m_viewOrchestrator->layout());'
    if constructor.count(call) != 1 or prepare.count(call) != 1 or engine.count(call) != 2:
        raise AssertionError('eager/lazy callers must reach the common owner')
    eager = constructor[constructor.index(call):constructor.index(call) + len(call)]
    lazy = prepare[prepare.index(call):prepare.index(call) + len(call)]
    return ('#include "recording_policy_owner_fixture.h"\nnamespace mgfx::test {\n' + helper +
            '\nvoid RecordingPolicyOwnerFixture::validateRecordingPolicy() const {\n'
            'const auto& cfg=m_cfg;\n' + guard + '\n}\n'
            'void RecordingPolicyOwnerFixture::constructMain() {\nvalidateRecordingPolicy();\nconst auto& q=m_cfg.quality;\n'
            'const auto initialPresentation = m_loop->presentationSurfaceState();\n'
            'const bool fixedFoveationActive = false;\n' + main +
            '\n}\nvoid RecordingPolicyOwnerFixture::constructEager() {\nvalidateRecordingPolicy();\n' + eager +
            '\n}\nvoid RecordingPolicyOwnerFixture::constructLazy() {\nvalidateRecordingPolicy();\n' +
            lazy + '\n}\n}\n')


class RecordingPolicyPropagation(unittest.TestCase):
    def test_actual_construction_reload_and_guard_sensitivity(self):
        output = ROOT / 'build-slice-checks/recording-policy-propagation'
        output.mkdir(parents=True, exist_ok=True)
        results_file = output / 'results.json'
        results_file.unlink(missing_ok=True)
        scratch = output / 'tmp'
        scratch.mkdir(exist_ok=True)
        env = os.environ.copy()
        env['TMPDIR'] = str(scratch)
        compiler = shlex.split(os.environ.get('CXX', 'c++'))
        glm = os.environ.get('MGFX_TEST_GLM_INCLUDE', str(ROOT / 'mGFX/build/_deps/glm-src'))
        flags = ['-std=c++23', '-O0', '-UNDEBUG', '-DGLM_ENABLE_EXPERIMENTAL',
                 '-DMGFX_ENABLE_IMPLICIT_GBUFFER=1',
                 '-DMGFX_TEST_POLICY_OWNER_FIXTURE', '-ffunction-sections', '-fdata-sections',
                 '-fsanitize=undefined', '-fno-sanitize-recover=undefined',
                 '-I' + str(ROOT / 'mGFX/tests/buffer_fixture'), '-I' + str(ROOT / 'mGFX/tests'),
                 '-I' + str(ROOT / 'mGFX/include'), '-I' + str(SCENE), '-I' + glm]
        if native := os.environ.get('MGFX_TEST_VULKAN_INCLUDE'):
            flags += ['-I' + native]
        with tempfile.TemporaryDirectory(dir=output) as folder:
            path = Path(folder)
            generated = path / 'owner.cpp'
            generated.write_text(owner_source())
            results = {'tmpdir': str(scratch), 'sources_sha256': {}, 'commands': [], 'controls': []}
            for source in (SCENE / 'Engine.cpp', SCENE / 'FrameOrchestrator.cpp',
                           SCENE / 'MeshPass.cpp', SCENE / 'PlanarReflectionPass.cpp',
                           ROOT / 'mGFX/tests/recording_policy_owner_fixture.h',
                           ROOT / 'mGFX/tests/test_refraction_admission.cpp', Path(__file__).resolve()):
                results['sources_sha256'][str(source.relative_to(ROOT))] = hashlib.sha256(source.read_bytes()).hexdigest()
            results['sources_sha256']['generated owner.cpp'] = hashlib.sha256(generated.read_bytes()).hexdigest()

            def invoke(command, cwd, timeout):
                result = subprocess.run(command, cwd=cwd, env=env, capture_output=True, text=True, timeout=timeout)
                results['commands'].append({'argv': list(map(str, command)), 'cwd': str(cwd),
                                            'timeout_seconds': timeout, 'returncode': result.returncode,
                                            'stdout': result.stdout, 'stderr': result.stderr})
                return result

            def compile_object(source, name):
                obj = path / (name + '.o')
                result = invoke(compiler + flags + ['-c', str(source), '-o', str(obj)], ROOT, 45)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                print(f'Compiled {name} successfully', flush=True)
                return obj

            mesh = compile_object(SCENE / 'MeshPass.cpp', 'mesh')
            reflection = compile_object(SCENE / 'PlanarReflectionPass.cpp', 'reflection')
            fixture = compile_object(ROOT / 'mGFX/tests/test_refraction_admission.cpp', 'fixture')
            owner = compile_object(generated, 'owner')

            def run(objects, name):
                binary = path / ('actual' if name == 'actual' else 'control')
                linked = invoke(compiler + ['-fsanitize=undefined', '-fno-sanitize-recover=undefined',
                    *map(str, objects), '-Wl,--gc-sections', '-o', str(binary)],
                    ROOT, 20)
                self.assertEqual(linked.returncode, 0, linked.stderr)
                print(f'Linked {name} successfully', flush=True)
                return invoke([str(binary)], path, 10)

            actual = run([mesh, reflection, fixture, owner], 'actual')
            self.assertEqual(actual.returncode, 0, actual.stdout + actual.stderr)
            self.assertIn('Reflection depth admission: cold and accepted surface cases passed', actual.stdout)
            self.assertIn('Owner policy propagation/reload: 90 actual recording cases passed', actual.stdout)
            print(actual.stdout, end='')

            mutations = (
                (generated, 'owner-default-policy', 'm_cfg.indirectDrawRecording,',
                 'IndirectDrawRecordingPolicy{},', 3, 'owner recording policy was reset or partially emitted'),
                (SCENE / 'PlanarReflectionPass.cpp', 'reflection-default-policy',
                 'config.indirectDrawRecording = indirectDrawRecording;',
                 'static_cast<void>(indirectDrawRecording);', 1, 'owner recording policy was reset or partially emitted'),
                (SCENE / 'MeshPass.cpp', 'reload-default-policy',
                 'new MeshPass(m_ctx, m_cfg, m_sharedPipelineLayout)',
                 'new MeshPass(m_ctx, [&] { auto cfg=m_cfg; cfg.indirectDrawRecording={}; return cfg; }(), m_sharedPipelineLayout)', 0,
                 'owner recording policy was reset or partially emitted'),
                (generated, 'owner-transport-depth',
                 'acceptedDepthFormat != VK_FORMAT_UNDEFINED\n        ? acceptedDepthFormat\n        : m_loop->presentationSurfaceState().depthFormat',
                 'm_loop->presentationSurfaceState().depthFormat', 3,
                 'reflection used unaccepted transport depth'),
                (generated, 'owner-no-cold-fallback',
                 'acceptedDepthFormat != VK_FORMAT_UNDEFINED\n        ? acceptedDepthFormat\n        : m_loop->presentationSurfaceState().depthFormat',
                 'acceptedDepthFormat', 3, 'cold reflection lost transport depth'),
            )
            detected = 0
            for source_path, name, before, after, index, expected in mutations:
                with self.subTest(defect=name):
                    source = source_path.read_text()
                    self.assertEqual(source.count(before), 1)
                    changed = path / 'control.cpp'
                    changed.write_text(source.replace(before, after, 1))
                    objects = [mesh, reflection, fixture, owner]
                    objects[index] = compile_object(changed, 'control')
                    defective = run(objects, name)
                    self.assertNotEqual(defective.returncode, 0, f'{name} substitution escaped fixture')
                    self.assertIn(expected, defective.stderr)
                    results['controls'].append({'name': name, 'expected_diagnostic': expected,
                                                'returncode': defective.returncode})
                    detected += 1
                    print(f'{name}: compiled and detected ({expected})', flush=True)
            if detected == len(mutations):
                results_file.write_text(json.dumps(results, indent=2) + '\n')


if __name__ == '__main__':
    unittest.main()
