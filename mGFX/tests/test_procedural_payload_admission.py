"""Run production payload, packet preparation, and recorder against host Vulkan sinks.

The fixture stubs surrounding engine resources; it does not exercise Vulkan drivers,
render-graph scheduling, shader compatibility, or the typed helper's compile failure.
"""
from pathlib import Path
import os
import re
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / 'build-slice-checks/procedural-payload-admission'


def run(command):
    return subprocess.run(command, cwd=ROOT, env=dict(os.environ, TMPDIR=str(OUT)),
                          capture_output=True, text=True, timeout=30)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    header = (ROOT / 'mGFX/include/mgfx/FrameRenderTypes.h').read_text()
    payload = block(header, 'struct ProceduralPayload {') + ';\n'
    helper = block(payload, '    void setPushConstants(const T& data) {')
    if not re.search(r'static_assert\s*\(\s*sizeof\(T\)\s*%\s*4U?\s*==\s*0U?', helper):
        raise AssertionError('typed helper no longer asserts four-byte size')
    setter = block((ROOT / 'mGFX/src/Engine.cpp').read_text(),
                   'void Engine::setProceduralPayload(const ProceduralPayload& payload) {')
    pass_header = (ROOT / 'mGFX/include/mgfx/ProceduralWorldPass.h').read_text()
    pass_source = (ROOT / 'mGFX/src/ProceduralWorldPass.cpp').read_text()
    packet = block(pass_header, 'struct PreparedGeometryDraw {') + ';\n'
    invalidate = block(pass_header, 'void invalidateTemporalHistory() noexcept {') + '\n'
    begin = block(pass_source, 'void ProceduralWorldPass::beginGeometryFrame(')
    prepare = block(pass_source, 'const ProceduralWorldPass::PreparedGeometryDraw& ProceduralWorldPass::prepareGeometryDraw(')
    recorder = block(pass_source, 'void ProceduralWorldPass::execute(VkCommandBuffer cmd,')
    scene = (ROOT / 'mGFX/src/ScenePass.cpp').read_text()
    registration = block(scene, 'if (plan.primaryKind == ProceduralPayload::Kind::Geometry) {')
    if not re.search(r'const auto\* geometryDraw\s*=\s*&owner->prepareGeometryDraw\s*\(', registration):
        raise AssertionError('geometry callback is not wired to the prepared packet')
    if 'm_proceduralWorldPass->beginGeometryFrame(frameIndex)' not in scene:
        raise AssertionError('frame retirement no longer releases the geometry packet slot')
    callback = block(registration, '[owner, geometryDraw](VkCommandBuffer cmd) {')
    if 'owner->execute(cmd, *geometryDraw)' not in callback:
        raise AssertionError('geometry callback does not consume the sealed packet')
    (OUT / 'prepared_geometry_struct.inc').write_text(packet)
    (OUT / 'invalidate_geometry.inc').write_text(invalidate)
    (OUT / 'geometry_callback.inc').write_text('auto callback = ' + callback + ';\n')
    source_file = OUT / 'payload_struct.inc'
    binary = OUT / 'contract'
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    command = compiler + ['-std=c++23', '-O0', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
                          '-Wno-unused-parameter', '-Wno-missing-field-initializers',
                          '-fsanitize=undefined', '-fno-sanitize-recover=undefined',
                          '-I' + str(OUT), '-I' + str(ROOT / 'mGFX/include'),
                          str(ROOT / 'mGFX/tests/test_procedural_payload_admission.cpp'), '-o', str(binary)]
    bound = 'size <= kPushConstantCapacity && size % 4U == 0U'
    if payload.count(bound) != 1:
        raise AssertionError('payload predicate mutation boundary changed')
    previous_eye = 'hdr->hdrTarget(prevFrameIdx, key.viewSlot)'
    if prepare.count(previous_eye) != 1:
        raise AssertionError('previous-eye mutation boundary changed')
    cases = (
        ('baseline', payload, prepare, None),
        ('bound negative control', payload.replace(bound, 'true && size % 4U == 0U'),
         prepare, 'setter accepted out-of-bounds size'),
        ('alignment negative control', payload.replace(bound, 'size <= kPushConstantCapacity && true'),
         prepare, 'setter accepted unaligned size'),
        ('wrong-eye negative control', payload, prepare.replace(previous_eye, 'hdr->hdrTarget(prevFrameIdx, 0)'),
         'right previous frame/view descriptor incorrect'),
    )
    try:
        for name, contents, preparation, expected in cases:
            source_file.write_text(contents)
            (OUT / 'payload_methods.inc').write_text('\n'.join((setter, begin, preparation, recorder)) + '\n')
            build = run(command)
            if build.returncode:
                raise AssertionError(f'{name} compile failed (not a detected mutation):\n{build.stdout}{build.stderr}')
            result = run([str(binary)])
            if expected is None:
                if result.returncode:
                    raise AssertionError(f'{name} failed:\n{result.stdout}{result.stderr}')
                print(result.stdout.strip(), flush=True)
            else:
                if result.returncode == 0 or expected not in result.stderr:
                    raise AssertionError(f'{name} did not reach expected runtime assertion:\n{result.stdout}{result.stderr}')
                print(f'{name}: expected runtime assertion', flush=True)
    finally:
        source_file.write_text(payload)
        (OUT / 'payload_methods.inc').write_text('\n'.join((setter, begin, prepare, recorder)) + '\n')


if __name__ == '__main__':
    main()
