"""Exercise the actual static-cache constructor and replay method with host sinks."""
from pathlib import Path
import argparse
import subprocess

from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--output', type=Path, default=ROOT / 'build-slice-checks/static-scene-material')
args = parser.parse_args()
output = args.output.resolve()
output.relative_to(ROOT)
output.mkdir(parents=True, exist_ok=True)
cache = (ROOT / 'mGFX/include/mgfx/scene/StaticSceneDrawCache.h').read_text()
queue = (ROOT / 'mGFX/src/DrawQueue.cpp').read_text()
(output / 'actual_cache.inc').write_text(block(cache, 'class StaticSceneDrawCache {') + ';\n')
(output / 'actual_replay.inc').write_text(block(queue, 'void DrawQueue::drawStaticScene(') + '\n')
binary = output / 'contract'
subprocess.run(['c++', '-std=c++23', '-O0', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=undefined', '-fno-sanitize-recover=undefined',
                '-I' + str(output), str(ROOT / 'mGFX/tests/test_static_scene_cache_material.cpp'),
                '-o', str(binary)], cwd=ROOT, check=True)
subprocess.run([str(binary)], cwd=ROOT, check=True)
