"""Exercise production mesh batching predicates across recipe and temporal changes."""
from pathlib import Path
import os
import shlex
import subprocess
import sys
sys.dont_write_bytecode = True
from test_island_water_switch_admission import block
ROOT = Path(__file__).resolve().parents[2]


def main():
    out = ROOT / 'build-slice-checks/mesh-recipe-runs'
    out.mkdir(parents=True, exist_ok=True)
    src = (ROOT / 'mGFX/src/MeshPass.cpp').read_text()
    names = ('[[nodiscard]] bool sameVec4Exact(', '[[nodiscard]] bool sameMat4Exact(',
             '[[nodiscard]] bool sameTemporalPredecessor(',
             '[[nodiscard]] bool canShareOpaqueIndirectPacket(',
             '[[nodiscard]] bool canShareDirectInstanceRun(',
             '[[nodiscard]] bool canShareDirectIndexRun(')
    (out / 'mesh_predicates.inc').write_text('\n'.join(block(src, name) for name in names) + '\n')
    opaque = block(src, 'void MeshPass::playbackOpaqueMainPass(')
    translucent = block(src, 'void MeshPass::playbackTranslucentMainPass(')
    reflection = block(src, 'void MeshPass::playbackPlanarReflection(')
    assert 'first.alphaTestedShadow ? MeshSurfacePass::OpaqueAlphaMask' in opaque
    assert 'MeshSurfacePass::OpaqueImplicitGBuffer' in opaque
    assert 'first.alphaTestedShadow ? MeshSurfacePass::TranslucentAlphaMask' in translucent
    assert 'candidate.alphaTestedShadow != first.alphaTestedShadow' in translucent
    assert 'meshPipelineFor(MeshSurfacePass::OpaqueAlphaMask' in reflection
    print('source linkage: frozen mask, implicit, sorted translucency and reflection routes checked', flush=True)
    cmd = shlex.split(os.environ.get('CXX', 'c++')) + ['-std=c++23', '-O0', '-UNDEBUG',
        '-Wall', '-Wextra', '-Werror', '-fsanitize=undefined', '-fno-sanitize-recover=undefined',
        '-I' + str(out), '-I' + str(ROOT / 'mGFX/include'), str(ROOT / 'mGFX/tests/test_mesh_recipe_runs.cpp'),
        '-o', str(out / 'contract')]
    r = subprocess.run(cmd, cwd=ROOT, env=dict(os.environ, TMPDIR=str(out)), capture_output=True, text=True, timeout=30)
    if r.returncode: raise AssertionError('host compile failed:\n' + r.stdout + r.stderr)
    r = subprocess.run([str(out / 'contract')], cwd=ROOT, capture_output=True, text=True, timeout=5)
    if r.returncode: raise AssertionError('host check failed:\n' + r.stdout + r.stderr)
    print(r.stdout.strip())


if __name__ == '__main__': main()
