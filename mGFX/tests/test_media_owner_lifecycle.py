"""Exercise extracted media depth preparation and recording with host Vulkan sinks."""
from pathlib import Path
import os
import shlex
import subprocess
import sys
sys.dont_write_bytecode = True
from test_island_water_switch_admission import block
ROOT = Path(__file__).resolve().parents[2]


def main():
    out = ROOT / 'build-slice-checks/media-owner-lifecycle'
    out.mkdir(parents=True, exist_ok=True)
    source = (ROOT / 'mGFX/src/ProceduralWorldPass.cpp').read_text()
    header = (ROOT / 'mGFX/include/mgfx/ProceduralWorldPass.h').read_text()
    (out / 'media_structs.inc').write_text('\n'.join(block(header, x) + ';' for x in
        ('struct PreparedMediaDepth {', 'struct PreparedMediaDraw {')) + '\n')
    (out / 'media_methods.inc').write_text('\n'.join(block(source, x) for x in (
        'ProceduralWorldPass::PreparedMediaDepth ProceduralWorldPass::prepareMediaDepth(',
        'void ProceduralWorldPass::executeMedia(')) + '\n')
    scene = (ROOT / 'mGFX/src/ScenePass.cpp').read_text()
    passes = block(scene, 'FrameFogVolumeObservation ScenePass::registerPasses(')
    assert 'if (plan.primaryKind == ProceduralPayload::Kind::Geometry)' in passes
    assert passes.index('nameLateOpaqueScene') < passes.index('const auto registerMedia') < passes.index('nameOpaqueSceneCopy')
    assert 'graph.requireImageBinding(sampled.graphResourceName,' in passes
    assert 'VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT' in passes
    assert 'VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT' in passes
    plan = (ROOT / 'mGFX/src/Engine_FramePlan.cpp').read_text()
    assert plan.index('retainPayload(plan.proceduralPayload)') < plan.index('if (!prepareRigidHistory)')
    assert plan.index('retainPayload(plan.environmentVolumePayload)') < plan.index('if (!prepareRigidHistory)')
    print('source linkage: unique geometry/mist route, producer identity and depth ordering checked', flush=True)
    cmd = shlex.split(os.environ.get('CXX', 'c++')) + ['-std=c++23', '-O0', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
        '-Wno-missing-field-initializers', '-fsanitize=undefined', '-fno-sanitize-recover=undefined',
        '-I' + str(out), '-I' + str(ROOT / 'mGFX/include'), str(ROOT / 'mGFX/tests/test_media_owner_lifecycle.cpp'), '-o', str(out / 'contract')]
    build = subprocess.run(cmd, cwd=ROOT, env=dict(os.environ, TMPDIR=str(out)), capture_output=True, text=True, timeout=30)
    if build.returncode: raise AssertionError('compile failed:\n' + build.stdout + build.stderr)
    run = subprocess.run([str(out / 'contract')], cwd=ROOT, capture_output=True, text=True, timeout=5)
    if run.returncode: raise AssertionError('host check failed:\n' + run.stdout + run.stderr)
    print(run.stdout.strip())


if __name__ == '__main__': main()
